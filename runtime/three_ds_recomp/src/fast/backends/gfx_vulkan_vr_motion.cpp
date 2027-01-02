// VR Application SpaceWarp's real motion vectors.
//
// Each of the eyes' opaque scene draws is noted as it is drawn (VrMotionNote): its geometry in the frame's buffers,
// its vertex uniforms for each eye, and the same draw's uniforms of the picture before (found by its temporal
// identity, which nearly every opaque scene draw keeps from one picture to the next). At
// the frame's end (VrMotionDraw) they are drawn once more, without textures, into a small image an eye - the
// runtime's recommended size with SpaceWarp's margin round it - with the temporal vertex program
// (BuildPicaVertexInstrumentation: the program run on both pictures' uniforms) and one fragment program that
// writes the difference of the two positions in the headset's normalized device coordinates:
// motion = current - previous (xyz), as Meta's and Khronos's documentation has it. The
// head's, the stick's and each thing's own motion are in it; the layer's delta pose stays identity.
//
// The eyes' atlas holds the picture turned a quarter (its x runs up the picture, its y across it: the scan-out,
// ExecuteNativePicaDisplayGraph), drawn over the picture's frustum; the headset shows each eye over its own field
// of view (the cut parts' fields, or the frustum). So each position is taken from the atlas's clip space to the
// eye's field of view's (the push constants: x from the atlas's y, y from its x, each scaled and shifted), and its
// depth is written as 1 - near / w (forward; w is the distance from the eye in game units), the runtime told near and
// far in metres (kWarpFarDepth: the far limit's depth, where nothing was drawn).
//
// Both eyes are drawn at once (multiview, an image layer an eye). Their uniforms differ in the projection's offset
// alone, which moves every one of a draw's vertices by the same clip space vector: the vertex program runs on the
// left eye's uniforms and the right eye's view adds that vector (EyeShift). A draw whose eyes differ in anything
// else is drawn once for each eye, seen by that eye's view only.
//
// The images belong to the picture's slot (direct drawing: one pair a slot), so a picture and its motion can never
// be mismatched: the headset copies them into SpaceWarp's images when it shows the picture (zero motion when it
// shows one again).

#include "gfx_vulkan_pica_internal.h"
#include "gfx_vulkan_openxr.h"
#include "fast/backends/gfx_vulkan_device_wait.h"
#include "fast/vr/vr_head.h"
#include "fast/vr/vr_pass_map.h"
#include "fast/extension/pica_rigid_motion.h"
#include "fast/extension/pica_uniform_layout.h"
#include "fast/renderer/shaderc_compiler.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#ifdef ENABLE_OOT3D_VULKAN

namespace Fast {
namespace Vr {
extern std::atomic<int64_t> gSceneChangeNs;   // gfx_vulkan_openxr.cpp: NoteSceneChange's time
}
namespace {

constexpr int kMotionTargets = 6;   // One a direct slot, VrVulkan's kDirectSlots, and the PC test's
constexpr uint32_t kMaxBindings = 16U;
constexpr uint32_t kMaxAttributes = 16U;
constexpr uint64_t kSceneryOwner = 0x53434E5259ULL;   // The identities made here, of draws that came without one

// The push constants: the instrumentation's (rigid motion, jitter: both zero here) and the pass's own
struct MotionPush {
    float RigidMotion[4] = {};
    float Jitter[4] = {};
    float AcrossFromAtlasY[4] = {};   // x = a * atlas y + b * w; the left eye's (a, b), the right eye's
    float UpFromAtlasX[4] = {};       // y = c * atlas x + d * w; the left eye's (c, d), the right eye's
    float Depth[4] = {};              // Near in game units, the vectors' y sign, the margin's x and y scale
    // A draw's own: the right eye's clip x, y and w less the left's, in this picture and in the one before
    // (EyeShift); and which eye sees it (kBothEyes, 0 or 1)
    struct Eyes {
        float Current[3] = {};
        float Only = 0.0F;
        float Previous[3] = {};
        float Unused = 0.0F;
        bool operator==(const Eyes&) const = default;
    } Draw;
};
static_assert(sizeof(MotionPush) == 112U);
constexpr float kBothEyes = -1.0F;
constexpr uint32_t kEyeViews = 0b11U;   // The pass's views: a layer an eye

constexpr const char* kMotionPushBlock =
    "layout(push_constant) uniform Oot3dDrawState { vec4 rigid_motion; vec4 jitter; } oot3d_draw;\n";
constexpr const char* kMotionPushBlockWide =
    "layout(push_constant) uniform Oot3dDrawState { vec4 rigid_motion; vec4 jitter; vec4 motion_x; vec4 motion_y; "
    "vec4 motion_depth; vec4 motion_eyes; vec4 motion_eyes_before; } oot3d_draw;\n";
constexpr const char* kMotionVersion = "#version 450\n";
constexpr const char* kMotionVersionViews = "#version 450\n#extension GL_EXT_multiview : require\n";
// Before the program's last brace: both positions taken to this view's eye, the drawn one into the margin's image
constexpr const char* kMotionVertexTail =
    "    {\n"
    "        vec4 oot3d_c = oot3d_current_clip, oot3d_p = oot3d_previous_clip;\n"
    "        float oot3d_eye = float(gl_ViewIndex);\n"
    "        oot3d_c.xyw += oot3d_eye * oot3d_draw.motion_eyes.xyz;\n"
    "        oot3d_p.xyw += oot3d_eye * oot3d_draw.motion_eyes_before.xyz;\n"
    "        vec2 oot3d_x = mix(oot3d_draw.motion_x.xy, oot3d_draw.motion_x.zw, oot3d_eye);\n"
    "        vec2 oot3d_y = mix(oot3d_draw.motion_y.xy, oot3d_draw.motion_y.zw, oot3d_eye);\n"
    "        vec4 oot3d_lc = vec4(oot3d_x.x * oot3d_c.y + oot3d_x.y * oot3d_c.w,\n"
    "                             oot3d_y.x * oot3d_c.x + oot3d_y.y * oot3d_c.w,\n"
    "                             oot3d_c.w - oot3d_draw.motion_depth.x, oot3d_c.w);\n"
    "        vec4 oot3d_lp = vec4(oot3d_x.x * oot3d_p.y + oot3d_x.y * oot3d_p.w,\n"
    "                             oot3d_y.x * oot3d_p.x + oot3d_y.y * oot3d_p.w,\n"
    "                             oot3d_p.w - oot3d_draw.motion_depth.x, oot3d_p.w);\n"
    "        gl_Position = vec4(oot3d_lc.xy * oot3d_draw.motion_depth.zw, oot3d_lc.z, oot3d_lc.w);\n"
    "        // The other eye's draw: outside this view\n"
    "        if (oot3d_draw.motion_eyes.w >= 0.0 && oot3d_draw.motion_eyes.w != oot3d_eye)\n"
    "            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "        oot3d_lc.y *= oot3d_draw.motion_depth.y;\n"
    "        oot3d_lp.y *= oot3d_draw.motion_depth.y;\n"
    "        oot3d_current_clip = oot3d_lc;\n"
    "        oot3d_previous_clip = oot3d_lp;\n"
    "    }\n";
constexpr const char* kMotionFragment =
    "#version 450\n"
    "layout(location=7) in vec4 oot3d_current_clip;\n"
    "layout(location=8) in vec4 oot3d_previous_clip;\n"
    "layout(location=0) out vec4 oot3d_motion;\n"
    "void main() {\n"
    "    vec3 current = oot3d_current_clip.xyz / oot3d_current_clip.w;\n"
    "    vec3 previous = oot3d_previous_clip.w > 1.0e-4 ? oot3d_previous_clip.xyz / oot3d_previous_clip.w : current;\n"
    "    vec3 motion = current - previous;\n"
    "    oot3d_motion = vec4(clamp(motion, vec3(-2.0), vec3(2.0)), 0.0);\n"
    "}\n";

// Fixed for the life of the process because it affects the descriptor layout.
bool MotionReuse() {
    static const bool enabled = Vr::CurrentSettings().MotionReuse;
    return enabled;
}

int MotionTraceLevel() {
    static const int level = [] {
        const char* value = std::getenv("TRIAEVUM_VR_MOTION_TRACE");
        return value != nullptr ? std::atoi(value) : 0;
    }();
    return level;
}

uint64_t Mix(uint64_t hash, uint64_t value) {
    hash ^= value + 0x9E3779B97F4A7C15ULL + (hash << 6U) + (hash >> 2U);
    return hash;
}

// A motion pipeline's key: its vertex program and vertex layout - of a draw, or of a recipe (the same fields)
template <typename Bindings, typename Attributes>
uint64_t MotionPipelineKey(uint64_t vertexKey, uint64_t topology, const Bindings& bindings, const Attributes& attributes) {
    uint64_t key = Mix(0x4D4F54494F4E3031ULL, vertexKey);
    key = Mix(key, topology);
    for (const auto& binding : bindings)
        key = Mix(key, (uint64_t(binding.Binding) << 40U) ^ (uint64_t(binding.ByteStride) << 8U) ^ (binding.PerInstance ? 1U : 0U));
    for (const auto& attribute : attributes)
        key = Mix(key, (uint64_t(attribute.Location) << 48U) ^ (uint64_t(attribute.Binding) << 40U) ^
                       (uint64_t(attribute.Format) << 32U) ^ (uint64_t(attribute.ComponentCount) << 24U) ^ attribute.ByteOffset);
    return key;
}

// Its vertex input, false when the device cannot read one of its formats from a vertex buffer
template <typename Bindings, typename Attributes>
bool MotionVertexInput(VkPhysicalDevice device, const Bindings& bindings, const Attributes& attributes,
                       std::vector<VkVertexInputBindingDescription>& bindingsOut,
                       std::vector<VkVertexInputAttributeDescription>& attributesOut) {
    bool usable = true;
    for (const auto& binding : bindings)
        bindingsOut.push_back({binding.Binding, binding.ByteStride,
                               binding.PerInstance ? VK_VERTEX_INPUT_RATE_INSTANCE : VK_VERTEX_INPUT_RATE_VERTEX});
    for (const auto& attribute : attributes) {
        const VkFormat format = ToNativeVkVertexFormat(attribute.Format, attribute.ComponentCount);
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(device, format, &properties);
        if ((properties.bufferFeatures & VK_FORMAT_FEATURE_VERTEX_BUFFER_BIT) == 0) usable = false;
        attributesOut.push_back({attribute.Location, attribute.Binding, format, attribute.ByteOffset});
    }
    return usable;
}

// The right eye's clip x, y and w less the left's for a draw's every vertex, when its eyes' uniforms differ in
// nothing but the projection rows' offsets: the vertex program's position is those rows by a point whose fourth
// coordinate is 1, then scaled and flipped as below (the shader generator's). False: they differ in more.
bool EyeShift(std::span<const uint8_t> left, std::span<const uint8_t> right, float shift[3]) {
    constexpr size_t kRows = Extension::kPicaPackedVertexFloatOffset, kRow = 4U * sizeof(float);
    shift[0] = shift[1] = shift[2] = 0.0F;
    if (left.size() != right.size() || left.size() < kRows + 4U * kRow) return false;
    if (left.data() == right.data()) return true;
    if (std::memcmp(left.data(), right.data(), kRows) != 0 ||
        std::memcmp(left.data() + kRows + 4U * kRow, right.data() + kRows + 4U * kRow, left.size() - kRows - 4U * kRow) != 0)
        return false;
    float offset[4] = {};
    for (size_t row = 0; row < 4U; ++row) {
        const uint8_t* l = left.data() + kRows + row * kRow;
        const uint8_t* r = right.data() + kRows + row * kRow;
        if (std::memcmp(l, r, 3U * sizeof(float)) != 0) return false;
        float before = 0.0F, after = 0.0F;
        std::memcpy(&before, l + 3U * sizeof(float), sizeof(float));
        std::memcpy(&after, r + 3U * sizeof(float), sizeof(float));
        offset[row] = after - before;
    }
    int32_t flipped = 0;
    float scale[2] = {};
    std::memcpy(&flipped, left.data() + sizeof(uint32_t), sizeof(flipped));
    std::memcpy(scale, left.data() + Extension::kPicaPackedVertexClipScaleDeltaOffset, sizeof(scale));
    shift[0] = offset[0] * (1.0F + scale[0]);
    shift[1] = offset[1] * (1.0F + scale[1]) * (flipped != 0 ? -1.0F : 1.0F);
    shift[2] = offset[3];
    return std::isfinite(shift[0]) && std::isfinite(shift[1]) && std::isfinite(shift[2]);
}

// A vertex program whose position is known to be the projection's rows by a point in the view
bool ProjectsViewPoints(const Renderer3ds::PicaVertexShaderHookLayout& hooks) {
    const auto* transform = hooks.TransformProgram();
    return transform != nullptr && transform->Available() && transform->ProjectionFirstUniform == 0U;
}

uint64_t SourceHash(std::string_view text) {
    uint64_t hash = 0xCBF29CE484222325ULL;   // FNV-1a
    for (const char c : text) hash = (hash ^ static_cast<uint8_t>(c)) * 0x100000001B3ULL;
    return hash ^ text.size();
}

// The file of the pipelines made (vr-motion-pipelines.bin): a header, the compiled vertex programs, the pipelines
constexpr char kKeptMagic[8] = {'O', 'Q', 'M', 'O', 'T', 'N', '0', '2'};   // 02: both eyes at once

} // namespace

struct GfxRenderingAPIVulkan::VrMotionState {
    struct Target {
        VkImage Color = VK_NULL_HANDLE, Depth = VK_NULL_HANDLE;
        VkDeviceMemory ColorMemory = VK_NULL_HANDLE, DepthMemory = VK_NULL_HANDLE;
        VkImageView ColorView = VK_NULL_HANDLE, DepthView = VK_NULL_HANDLE;
        VkFramebuffer Framebuffer = VK_NULL_HANDLE;
    };
    Target Targets[kMotionTargets];
    VkExtent2D Inner{}, Margin{}, Whole{};   // An eye's; the images have a layer an eye
    VkFormat DepthFormat = VK_FORMAT_UNDEFINED;
    VkRenderPass RenderPass = VK_NULL_HANDLE;
    VkDescriptorSetLayout SetLayout = VK_NULL_HANDLE;
    VkPipelineLayout Layout = VK_NULL_HANDLE;
    VkDescriptorPool Pools[kFramesInFlight]{};
    BufferAllocation Uniforms[kFramesInFlight]{};
    VkShaderModule Fragment = VK_NULL_HANDLE;
    bool Failed = false;

    // One noted draw
    struct Draw {
        uint64_t PipelineKey = 0;
        VkBuffer Geometry = VK_NULL_HANDLE;
        std::array<std::pair<uint32_t, VkDeviceSize>, kMaxBindings> Bindings{};
        uint32_t BindingCount = 0;
        VkDeviceSize IndexOffset = 0;
        uint32_t IndexCount = 0;
        int32_t BaseVertex = 0;
        uint32_t VertexCount = 0;
        // In Bytes: the left eye's of this picture and of the one before; then the right eye's, unless Shared
        size_t UniformFirst = 0;
        uint32_t UniformSize = 0;
        bool Shared = false;       // Drawn once for both eyes, the right one Eyes away
        MotionPush::Eyes Eyes;
    };
    std::vector<Draw> Draws;
    std::vector<uint8_t> Bytes;
    uint64_t NotedFrame = ~0ULL;
    bool Cut = false;
    uint64_t Recentres = 0;

    // The picture before's uniforms of each draw (by its temporal identity)
    struct Seen {
        uint64_t Frame = 0;
        uint64_t Program = 0;
        bool Several = false;      // Drawn more than once in a picture: which was which is not known
        std::vector<uint8_t> Left, Right;
        bool Shared = false;       // EyeShift's, of these
        float Shift[3] = {};
    };
    std::map<Renderer3ds::PicaTemporalIdentity, Seen> History;

    // The fields of view the picture is shown over (the scan-out's)
    Vr::Fov Drawn{};
    Vr::Fov Fields[2]{};
    bool FieldsValid = false;
    bool Flipped = false;

    VkFormat PassFormat = VK_FORMAT_UNDEFINED;   // The depth format the pass and its pipelines were made for

    // A vertex program's motion variant: its source, built at the program's first draw of a session, and its
    // compiled program - compiled once (shaderc: on the Quest a large part of a pipeline's cost), or kept from an
    // earlier start. Programs is the render thread's; the worker reads it, and both change it, under ProgramMutex.
    struct Program {
        uint64_t VertexKey = 0;
        uint64_t SourceHash = 0;         // Of the source the program was compiled from
        std::string Source;              // Empty until the program's first draw of this session
        std::vector<uint32_t> Spirv;     // Empty until compiled (or read from the file)
        bool Seen = false;               // Render thread: its first draw of this session came, the kept program checked
        bool Usable = true;              // Render thread: the source could be built
    };
    std::unordered_map<uint64_t, std::shared_ptr<Program>> Programs;
    std::mutex ProgramMutex;
    // Every pipeline made, kept for the next starts (under ProgramMutex)
    struct Kept {
        uint64_t VertexKey = 0;
        VkPrimitiveTopology Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        std::vector<VkVertexInputBindingDescription> Bindings;
        std::vector<VkVertexInputAttributeDescription> Attributes;
    };
    std::map<uint64_t, Kept> KeptPipelines;
    bool KeptDirty = false;
    bool KeptLoaded = false, KeptQueued = false;   // Render thread

    // Pipelines, one a vertex program and vertex layout, made on a thread of their own: ahead of play (from the
    // recipes when a vertex program is first drawn, and those kept from earlier starts as soon as the pass is
    // wanted), else when a draw first needs one (put first in the queue)
    enum class From : uint8_t { Recipes, Kept, Play };
    struct Job {
        uint64_t Key = 0;
        std::shared_ptr<Program> Vertex;
        std::vector<VkVertexInputBindingDescription> Bindings;
        std::vector<VkVertexInputAttributeDescription> Attributes;
        VkPrimitiveTopology Topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        From Source = From::Play;
    };
    struct PipelineEntry {
        std::atomic<int> State{0};   // 0 queued, 1 ready, 2 failed
        VkPipeline Pipeline = VK_NULL_HANDLE;
        std::atomic<bool> Discard{false};   // Its program was stale: destroyed once made
        uint64_t VertexKey = 0;
        bool Asked = false;   // Render thread: a draw has needed it
    };
    std::unordered_map<uint64_t, std::shared_ptr<PipelineEntry>> Pipelines;
    std::mutex QueueMutex;
    std::condition_variable Wake;
    std::deque<std::pair<std::shared_ptr<Job>, std::shared_ptr<PipelineEntry>>> Queue;
    bool Working = false;   // Under QueueMutex: the worker is making one
    bool Stop = false;
    std::thread Worker;

    // A pipeline asked for: its entry, queued (first when a draw waits for it)
    std::shared_ptr<PipelineEntry> Ask(std::shared_ptr<Job> job, bool first) {
        auto entry = std::make_shared<PipelineEntry>();
        entry->VertexKey = job->Vertex != nullptr ? job->Vertex->VertexKey : 0U;
        Pipelines.emplace(job->Key, entry);
        std::scoped_lock lock(QueueMutex);
        if (first) Queue.emplace_front(std::move(job), entry);
        else Queue.emplace_back(std::move(job), entry);
        Wake.notify_one();
        return entry;
    }

    // Counts for the log
    uint64_t MotionSets = 0, MotionBinds = 0, MotionRecords = 0, MotionRecordUs = 0;
    uint64_t Pictures = 0, NotedDraws = 0, Matched = 0, LeftOut = 0, NotReady = 0, DrawnCount = 0, DrawnTwice = 0;
    // The pipelines made ahead and in play (render thread; the worker's atomic)
    uint64_t FromRecipes = 0, FromKept = 0, MetInPlay = 0, AheadLate = 0;
    std::atomic<uint64_t> MadeAhead{0}, MadeInPlay{0}, DriverCompiled{0}, ProgramsCompiled{0}, Failures{0};
    uint64_t ToldPipelines = ~0ULL;
    std::chrono::steady_clock::time_point Told = std::chrono::steady_clock::now();
    std::filesystem::path KeptPath;
    void WriteKept();   // The worker's, once its queue is empty
    size_t ReadKept();  // The render thread's, once: the programs and pipelines read
    // The PC dump (TRIAEVUM_VR_MOTION_DUMP=<folder>)
    BufferAllocation Readback[kFramesInFlight]{};
    uint64_t ReadbackFrame[kFramesInFlight]{};
    bool ReadbackCoherent[kFramesInFlight]{};
};

// The file: the magic; the programs (vertex program key, source hash, words, the SPIR-V); the pipelines (key,
// vertex program key, topology, bindings, attributes). Little-endian, as every device it runs on.
void GfxRenderingAPIVulkan::VrMotionState::WriteKept() {
    if (KeptPath.empty()) return;
    std::vector<uint8_t> bytes;
    const auto put = [&](const void* data, size_t size) {
        const auto* first = static_cast<const uint8_t*>(data);
        bytes.insert(bytes.end(), first, first + size);
    };
    const auto put32 = [&](uint32_t value) { put(&value, 4U); };
    const auto put64 = [&](uint64_t value) { put(&value, 8U); };
    {
        std::scoped_lock lock(ProgramMutex);
        if (!KeptDirty) return;
        KeptDirty = false;
        put(kKeptMagic, sizeof(kKeptMagic));
        uint32_t programs = 0;
        for (const auto& [key, program] : Programs) programs += program->Spirv.empty() ? 0U : 1U;
        put32(programs);
        for (const auto& [key, program] : Programs) {
            if (program->Spirv.empty()) continue;
            put64(program->VertexKey);
            put64(program->SourceHash);
            put32(static_cast<uint32_t>(program->Spirv.size()));
            put(program->Spirv.data(), program->Spirv.size() * sizeof(uint32_t));
        }
        put32(static_cast<uint32_t>(KeptPipelines.size()));
        for (const auto& [key, kept] : KeptPipelines) {
            put64(key);
            put64(kept.VertexKey);
            put32(static_cast<uint32_t>(kept.Topology));
            put32(static_cast<uint32_t>(kept.Bindings.size()));
            for (const auto& binding : kept.Bindings) put32(binding.binding), put32(binding.stride), put32(binding.inputRate);
            put32(static_cast<uint32_t>(kept.Attributes.size()));
            for (const auto& attribute : kept.Attributes)
                put32(attribute.location), put32(attribute.binding), put32(attribute.format), put32(attribute.offset);
        }
    }
    // Written beside it and renamed over it: a session killed meanwhile leaves the last whole file
    std::error_code ignored;
    std::filesystem::create_directories(KeptPath.parent_path(), ignored);
    auto temporary = KeptPath;
    temporary += ".tmp";
    std::FILE* file = std::fopen(temporary.string().c_str(), "wb");
    if (file == nullptr) return;
    const bool written = std::fwrite(bytes.data(), 1U, bytes.size(), file) == bytes.size();
    std::fclose(file);
    if (written) std::filesystem::rename(temporary, KeptPath, ignored);
    if (!written || ignored)
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: %s could not be written\n", KeptPath.string().c_str());
}

size_t GfxRenderingAPIVulkan::VrMotionState::ReadKept() {
    if (KeptPath.empty()) return 0U;
    std::FILE* file = std::fopen(KeptPath.string().c_str(), "rb");
    if (file == nullptr) return 0U;
    std::vector<uint8_t> bytes;
    uint8_t chunk[65536];
    for (size_t read; (read = std::fread(chunk, 1U, sizeof(chunk), file)) != 0U;) bytes.insert(bytes.end(), chunk, chunk + read);
    std::fclose(file);
    size_t at = 0;
    bool good = bytes.size() >= sizeof(kKeptMagic) && std::memcmp(bytes.data(), kKeptMagic, sizeof(kKeptMagic)) == 0;
    at = sizeof(kKeptMagic);
    const auto take = [&](void* out, size_t size) {
        if (!good || bytes.size() - at < size) return good = false;
        std::memcpy(out, bytes.data() + at, size);
        at += size;
        return true;
    };
    const auto take32 = [&] { uint32_t value = 0; take(&value, 4U); return value; };
    const auto take64 = [&] { uint64_t value = 0; take(&value, 8U); return value; };
    std::vector<std::shared_ptr<Program>> programs;
    std::map<uint64_t, Kept> pipelines;
    const uint32_t programCount = take32();
    for (uint32_t index = 0; good && index < programCount && index < 4096U; ++index) {
        auto program = std::make_shared<Program>();
        program->VertexKey = take64();
        program->SourceHash = take64();
        const uint32_t words = take32();
        if (!good || words == 0U || words > (bytes.size() - at) / 4U) { good = false; break; }
        program->Spirv.resize(words);
        take(program->Spirv.data(), size_t(words) * 4U);
        programs.push_back(std::move(program));
    }
    const uint32_t pipelineCount = take32();
    for (uint32_t index = 0; good && index < pipelineCount && index < 65536U; ++index) {
        const uint64_t key = take64();
        Kept kept;
        kept.VertexKey = take64();
        kept.Topology = static_cast<VkPrimitiveTopology>(take32());
        const uint32_t bindings = take32();
        if (bindings > kMaxBindings) { good = false; break; }
        for (uint32_t binding = 0; good && binding < bindings; ++binding) {
            VkVertexInputBindingDescription description{};
            description.binding = take32();
            description.stride = take32();
            description.inputRate = static_cast<VkVertexInputRate>(take32());
            kept.Bindings.push_back(description);
        }
        const uint32_t attributes = take32();
        if (attributes > kMaxAttributes) { good = false; break; }
        for (uint32_t attribute = 0; good && attribute < attributes; ++attribute) {
            VkVertexInputAttributeDescription description{};
            description.location = take32();
            description.binding = take32();
            description.format = static_cast<VkFormat>(take32());
            description.offset = take32();
            kept.Attributes.push_back(description);
        }
        if (good) pipelines.emplace(key, std::move(kept));
    }
    if (!good) {
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: %s could not be read - started anew\n",
                     KeptPath.string().c_str());
        return 0U;
    }
    std::scoped_lock lock(ProgramMutex);
    for (auto& program : programs)
        if (!Programs.contains(program->VertexKey)) Programs.emplace(program->VertexKey, std::move(program));
    for (auto& [key, kept] : pipelines) KeptPipelines.emplace(key, std::move(kept));
    return pipelines.size();
}

// The pass, the layout, the fragment program and the thread making the pipelines: made the first time the pass is
// wanted (before any draw: the pipelines are made ahead of play), and when the depth format changes
bool GfxRenderingAPIVulkan::VrMotionEnsurePass(VkFormat depthFormat) {
    auto& m = *mVrMotion;
    if (m.Failed) return false;
    if (m.RenderPass != VK_NULL_HANDLE) return true;
    const auto fail = [&](const char* what) {
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pass: %s - off for the session (zero motion)\n", what);
        m.Failed = true;
        return false;
    };
    if (!mMultiviewEnabled) return fail("the device draws no two views at once");
    {
        VkAttachmentDescription attachments[2]{};
        attachments[0].format = VK_FORMAT_R16G16B16A16_SFLOAT;
        attachments[0].samples = VK_SAMPLE_COUNT_1_BIT;
        attachments[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachments[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachments[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachments[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachments[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        attachments[1] = attachments[0];
        attachments[1].format = depthFormat;
        attachments[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachments[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        const VkAttachmentReference depth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &color;
        subpass.pDepthStencilAttachment = &depth;
        VkSubpassDependency dependencies[2]{};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                       VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_MEMORY_READ_BIT;
        VkRenderPassMultiviewCreateInfo viewsInfo{VK_STRUCTURE_TYPE_RENDER_PASS_MULTIVIEW_CREATE_INFO};
        viewsInfo.subpassCount = 1;
        viewsInfo.pViewMasks = &kEyeViews;
        viewsInfo.correlationMaskCount = 1;
        viewsInfo.pCorrelationMasks = &kEyeViews;
        VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        passInfo.pNext = &viewsInfo;
        passInfo.attachmentCount = 2;
        passInfo.pAttachments = attachments;
        passInfo.subpassCount = 1;
        passInfo.pSubpasses = &subpass;
        passInfo.dependencyCount = 2;
        passInfo.pDependencies = dependencies;
        if (vkCreateRenderPass(mDevice, &passInfo, nullptr, &m.RenderPass) != VK_SUCCESS) return fail("no render pass");
        m.PassFormat = depthFormat;
    }
    if (m.SetLayout != VK_NULL_HANDLE) return true;
    const VkDescriptorType uniformType = MotionReuse() ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
                                                       : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    const VkDescriptorSetLayoutBinding bindings[2]{
        {0, uniformType, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr},
        {6, uniformType, 1, VK_SHADER_STAGE_VERTEX_BIT, nullptr}};
    VkDescriptorSetLayoutCreateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    setInfo.bindingCount = 2;
    setInfo.pBindings = bindings;
    if (vkCreateDescriptorSetLayout(mDevice, &setInfo, nullptr, &m.SetLayout) != VK_SUCCESS) return fail("no set layout");
    const VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(MotionPush)};
    VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &m.SetLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &push;
    if (vkCreatePipelineLayout(mDevice, &layoutInfo, nullptr, &m.Layout) != VK_SUCCESS) return fail("no pipeline layout");
    const VkDescriptorPoolSize size{uniformType, 4096U};
    VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    poolInfo.maxSets = 2048U;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &size;
    for (auto& pool : m.Pools)
        if (vkCreateDescriptorPool(mDevice, &poolInfo, nullptr, &pool) != VK_SUCCESS) return fail("no descriptor pool");
    const auto spirv = Renderer::CompileShadercSpirv(kMotionFragment, Renderer::SpirvStage::Fragment, "vr_motion.frag");
    VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
    moduleInfo.codeSize = spirv.size() * sizeof(uint32_t);
    moduleInfo.pCode = spirv.data();
    if (spirv.empty() || vkCreateShaderModule(mDevice, &moduleInfo, nullptr, &m.Fragment) != VK_SUCCESS)
        return fail("its fragment program could not be made");
    m.KeptPath = mVrMotionKeptPath;
    // The thread that makes the pipelines
    m.Worker = std::thread([this] {
        auto& state = *mVrMotion;
        using Clock = std::chrono::steady_clock;
        const auto msSince = [](Clock::time_point since) {
            return std::chrono::duration<double, std::milli>(Clock::now() - since).count();
        };
        // A run of work from an empty queue to an empty queue, told when it ends
        Clock::time_point runStart{};
        uint64_t runJobs = 0, runMade = 0, runAhead = 0, runCompiled = 0, runPrograms = 0;
        double runProgramMs = 0.0, runPipelineMs = 0.0;
        for (;;) {
            std::pair<std::shared_ptr<VrMotionState::Job>, std::shared_ptr<VrMotionState::PipelineEntry>> item;
            {
                std::unique_lock lock(state.QueueMutex);
                state.Working = false;
                if (state.Queue.empty() && runJobs != 0U) {
                    // The run is over: told, and what was made kept for the next start
                    lock.unlock();
                    std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: %llu made in %.1f s (%llu ahead of play, %llu in "
                                         "play; %llu compiled by the driver in %.0f ms, %llu vertex programs compiled in %.0f ms, the "
                                         "rest from the caches); %llu made this session\n",
                                 static_cast<unsigned long long>(runMade), msSince(runStart) / 1000.0,
                                 static_cast<unsigned long long>(runAhead), static_cast<unsigned long long>(runMade - runAhead),
                                 static_cast<unsigned long long>(runCompiled), runPipelineMs,
                                 static_cast<unsigned long long>(runPrograms), runProgramMs,
                                 static_cast<unsigned long long>(state.MadeAhead.load() + state.MadeInPlay.load()));
                    runJobs = runMade = runAhead = runCompiled = runPrograms = 0U;
                    runProgramMs = runPipelineMs = 0.0;
                    state.WriteKept();
                    lock.lock();
                }
                state.Wake.wait(lock, [&] { return state.Stop || !state.Queue.empty(); });
                if (state.Stop) return;
                item = std::move(state.Queue.front());
                state.Queue.pop_front();
                state.Working = true;
            }
            if (runJobs++ == 0U) runStart = Clock::now();
            const auto& job = *item.first;
            const auto start = Clock::now();
            VkPipeline pipeline = VK_NULL_HANDLE;
            VkShaderModule vertex = VK_NULL_HANDLE;
            // Its vertex program: compiled once for all its pipelines (kept in the file for the next starts)
            std::vector<uint32_t> spirv;
            std::string source;
            uint64_t sourceHash = 0;
            {
                std::scoped_lock lock(state.ProgramMutex);
                spirv = job.Vertex->Spirv;
                if (spirv.empty()) source = job.Vertex->Source, sourceHash = job.Vertex->SourceHash;
            }
            if (spirv.empty() && !source.empty()) {
                const auto compileStart = Clock::now();
                try {
                    spirv = Renderer::CompileShadercSpirv(source, Renderer::SpirvStage::Vertex, "vr_motion.vert");
                } catch (const std::exception& error) {
                    std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pass: a vertex program failed (%s)\n", error.what());
                }
                runProgramMs += msSince(compileStart);
                ++runPrograms;
                state.ProgramsCompiled.fetch_add(1U);
                if (!spirv.empty()) {
                    std::scoped_lock lock(state.ProgramMutex);
                    if (job.Vertex->Spirv.empty() && job.Vertex->SourceHash == sourceHash) {
                        job.Vertex->Spirv = spirv;
                        state.KeptDirty = true;
                    }
                }
            }
            if (!spirv.empty()) {
                VkShaderModuleCreateInfo moduleInfo{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
                moduleInfo.codeSize = spirv.size() * sizeof(uint32_t);
                moduleInfo.pCode = spirv.data();
                vkCreateShaderModule(mDevice, &moduleInfo, nullptr, &vertex);
            }
            double pipelineMs = 0.0;
            if (vertex != VK_NULL_HANDLE) {
                const VkPipelineShaderStageCreateInfo stages[2]{
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT,
                     vertex, "main", nullptr},
                    {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT,
                     state.Fragment, "main", nullptr}};
                VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
                vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(job.Bindings.size());
                vertexInput.pVertexBindingDescriptions = job.Bindings.data();
                vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(job.Attributes.size());
                vertexInput.pVertexAttributeDescriptions = job.Attributes.data();
                VkPipelineInputAssemblyStateCreateInfo inputAssembly{
                    VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
                inputAssembly.topology = job.Topology;
                VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
                viewport.viewportCount = 1;
                viewport.scissorCount = 1;
                VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
                raster.polygonMode = VK_POLYGON_MODE_FILL;
                raster.lineWidth = 1.0F;
                raster.cullMode = VK_CULL_MODE_NONE;   // The quarter turn mirrors the winding; opaque, depth tested
                raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
                VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
                multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
                VkPipelineDepthStencilStateCreateInfo depthStencil{
                    VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
                depthStencil.depthTestEnable = VK_TRUE;
                depthStencil.depthWriteEnable = VK_TRUE;
                depthStencil.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
                VkPipelineColorBlendAttachmentState blend{};
                blend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                       VK_COLOR_COMPONENT_A_BIT;
                VkPipelineColorBlendStateCreateInfo colorBlend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
                colorBlend.attachmentCount = 1;
                colorBlend.pAttachments = &blend;
                const VkDynamicState dynamicStates[2]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
                VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
                dynamic.dynamicStateCount = 2;
                dynamic.pDynamicStates = dynamicStates;
                VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
                pipelineInfo.stageCount = 2;
                pipelineInfo.pStages = stages;
                pipelineInfo.pVertexInputState = &vertexInput;
                pipelineInfo.pInputAssemblyState = &inputAssembly;
                pipelineInfo.pViewportState = &viewport;
                pipelineInfo.pRasterizationState = &raster;
                pipelineInfo.pMultisampleState = &multisample;
                pipelineInfo.pDepthStencilState = &depthStencil;
                pipelineInfo.pColorBlendState = &colorBlend;
                pipelineInfo.pDynamicState = &dynamic;
                pipelineInfo.layout = state.Layout;
                pipelineInfo.renderPass = state.RenderPass;
                const auto pipelineStart = Clock::now();
                if (vkCreateGraphicsPipelines(mDevice, mPipelineCache, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS)
                    pipeline = VK_NULL_HANDLE;
                pipelineMs = msSince(pipelineStart);
                vkDestroyShaderModule(mDevice, vertex, nullptr);
            }
            // One the driver's cache held takes a millisecond or two; compiled, the cache is written to the disk soon
            // after (the frame's end: mVrMotionCompiled)
            if (pipeline != VK_NULL_HANDLE && pipelineMs > 4.0) {
                ++runCompiled;
                runPipelineMs += pipelineMs;
                state.DriverCompiled.fetch_add(1U);
                mVrMotionCompiled.fetch_add(1U);
            }
            if (pipeline != VK_NULL_HANDLE && item.second->Discard.load()) {
                vkDestroyPipeline(mDevice, pipeline, nullptr);   // Of a stale program: never drawn with
                pipeline = VK_NULL_HANDLE;
            } else if (pipeline != VK_NULL_HANDLE) {
                ++runMade;
                (job.Source == VrMotionState::From::Play ? state.MadeInPlay : state.MadeAhead).fetch_add(1U);
                if (job.Source != VrMotionState::From::Play) ++runAhead;
                std::scoped_lock lock(state.ProgramMutex);
                if (!state.KeptPipelines.contains(job.Key)) {
                    state.KeptPipelines.emplace(job.Key, VrMotionState::Kept{job.Vertex->VertexKey, job.Topology, job.Bindings,
                                                                               job.Attributes});
                    state.KeptDirty = true;
                }
            } else if (!item.second->Discard.load()) {
                state.Failures.fetch_add(1U);
            }
            item.second->Pipeline = pipeline;
            item.second->State.store(pipeline != VK_NULL_HANDLE ? 1 : 2, std::memory_order_release);
            if (job.Source != VrMotionState::From::Play) mVrMotionAheadDone.fetch_add(1U);
            if (MotionTraceLevel() >= 1)
                std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipeline %016llx (%s) %s in %.0f ms (the pipeline %.0f ms)\n",
                             static_cast<unsigned long long>(job.Key),
                             job.Source == VrMotionState::From::Recipes ? "from the recipes"
                             : job.Source == VrMotionState::From::Kept  ? "kept from before" : "met in play",
                             pipeline != VK_NULL_HANDLE ? "made" : "FAILED", msSince(start), pipelineMs);
        }
    });
    return true;
}

// The pipelines kept from earlier starts (the file read once a session), asked for as soon as the pass is wanted:
// made ahead of play, from the driver's cache, before any draw needs them
void GfxRenderingAPIVulkan::VrMotionQueueKept() {
    auto& m = *mVrMotion;
    if (m.KeptQueued || m.RenderPass == VK_NULL_HANDLE) return;
    m.KeptQueued = true;
    if (!m.KeptLoaded) {
        m.KeptLoaded = true;
        const size_t read = m.ReadKept();
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: %zu kept from earlier starts (%zu vertex programs), "
                             "made ahead of play\n", read, m.Programs.size());
    }
    std::vector<std::shared_ptr<VrMotionState::Job>> jobs;
    {
        std::scoped_lock lock(m.ProgramMutex);
        for (const auto& [key, kept] : m.KeptPipelines) {
            if (m.Pipelines.contains(key)) continue;
            const auto program = m.Programs.find(kept.VertexKey);
            // A program neither kept compiled nor drawn yet this session: asked for once it is drawn
            if (program == m.Programs.end() || (program->second->Spirv.empty() && program->second->Source.empty())) continue;
            auto job = std::make_shared<VrMotionState::Job>();
            job->Key = key;
            job->Vertex = program->second;
            job->Bindings = kept.Bindings;
            job->Attributes = kept.Attributes;
            job->Topology = kept.Topology;
            job->Source = VrMotionState::From::Kept;
            jobs.push_back(std::move(job));
        }
    }
    for (auto& job : jobs) {
        m.Ask(std::move(job), false);
        ++m.FromKept;
        mVrMotionAheadQueued.fetch_add(1U);
    }
}

// A vertex program's first draw: the pipelines every recipe of it can need in the pass (an opaque scene draw's: the
// note's own rule) asked for at once, ahead of their draws. The recipes are those the colour pipelines are made
// ahead from - the shipped lists and this installation's learned ones - so a vertex layout the colour pipelines
// know has its motion pipeline too.
void GfxRenderingAPIVulkan::VrMotionDerive(uint64_t vertexKey) {
    auto& m = *mVrMotion;
    const auto program = m.Programs.find(vertexKey);
    if (program == m.Programs.end() || m.RenderPass == VK_NULL_HANDLE) return;
    size_t asked = 0;
    for (const auto& recipe : mPicaPipelineRecipes) {
        if (recipe.VertexShaderKey != vertexKey) continue;
        Renderer3ds::NativeBlendState blend{};
        blend.Enabled = recipe.Blend.Enabled;
        blend.EquationRgb = recipe.Blend.EquationRgb;
        blend.EquationAlpha = recipe.Blend.EquationAlpha;
        blend.SourceRgb = recipe.Blend.SourceRgb;
        blend.DestRgb = recipe.Blend.DestRgb;
        blend.SourceAlpha = recipe.Blend.SourceAlpha;
        blend.DestAlpha = recipe.Blend.DestAlpha;
        if (recipe.FragmentOperationMode != 0U || !recipe.DepthTestEnabled || !recipe.DepthWriteEnabled ||
            !Renderer3ds::PicaBlendReplacesDestination(blend) || recipe.AlphaTestEnabled ||
            recipe.VertexBindings.size() > kMaxBindings || recipe.VertexAttributes.size() > kMaxAttributes)
            continue;
        const uint64_t key = MotionPipelineKey(vertexKey, static_cast<uint64_t>(recipe.Topology), recipe.VertexBindings,
                                               recipe.VertexAttributes);
        if (m.Pipelines.contains(key)) continue;
        auto job = std::make_shared<VrMotionState::Job>();
        job->Key = key;
        job->Vertex = program->second;
        job->Topology = ToNativeVkTopology(recipe.Topology);
        job->Source = VrMotionState::From::Recipes;
        if (!MotionVertexInput(mPhysicalDevice, recipe.VertexBindings, recipe.VertexAttributes, job->Bindings, job->Attributes)) {
            auto entry = std::make_shared<VrMotionState::PipelineEntry>();
            entry->State.store(2);
            entry->VertexKey = vertexKey;
            m.Pipelines.emplace(key, entry);
            continue;
        }
        m.Ask(std::move(job), false);
        ++asked;
    }
    m.FromRecipes += asked;
    mVrMotionAheadQueued.fetch_add(asked);
    std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: vertex program %016llx first drawn - %zu more asked for from "
                         "its recipes, %zu pipelines in all\n", static_cast<unsigned long long>(vertexKey), asked, m.Pipelines.size());
}

// A vertex program's first draw of the session (any of the eyes' scene draws, VrMotionSee: the title's and the
// file select's come before play, under the preparation screen): its motion variant built, a kept compiled copy
// checked against it, and the pipelines of its recipes asked for. False when the program has no motion variant.
bool GfxRenderingAPIVulkan::VrMotionFirstSight(const GfxNativePicaDrawView& draw) {
    auto& m = *mVrMotion;
    // The vertex program's motion variant: built at its first draw of the session. A program kept from an earlier
    // start whose source has changed since (another build) is compiled again, and its pipelines made again.
    auto programIt = m.Programs.find(draw.VertexShaderKey);
    if (programIt == m.Programs.end()) {
        auto made = std::make_shared<VrMotionState::Program>();
        made->VertexKey = draw.VertexShaderKey;
        std::scoped_lock lock(m.ProgramMutex);   // The worker reads the map when it writes the file
        programIt = m.Programs.emplace(draw.VertexShaderKey, std::move(made)).first;
    }
    const std::shared_ptr<VrMotionState::Program> program = programIt->second;
    if (!program->Seen) {
        program->Seen = true;
        std::vector<std::shared_ptr<VrMotionState::Job>> again;
        auto variant = Extension::BuildPicaVertexInstrumentation(draw.VertexShaderSource, draw.VertexShaderKey,
                                                                  draw.TemporalVertexProgram, true, false);
        const size_t push = variant.Source.find(kMotionPushBlock);
        const bool versioned = variant.Source.starts_with(kMotionVersion);
        const size_t end = variant.Source.find_last_of('}');
        program->Usable = variant.Applied && variant.TemporalApplied && versioned && push != std::string::npos &&
                          end != std::string::npos;
        if (program->Usable) {
            variant.Source.insert(end, kMotionVertexTail);
            variant.Source.replace(push, std::strlen(kMotionPushBlock), kMotionPushBlockWide);
            variant.Source.replace(0U, std::strlen(kMotionVersion), kMotionVersionViews);
            const uint64_t hash = SourceHash(variant.Source);
            std::scoped_lock lock(m.ProgramMutex);
            if (!program->Spirv.empty() && program->SourceHash != hash) {
                // Stale: its pipelines (none drawn with yet - this is its first draw) dropped, made again from the new one
                program->Spirv.clear();
                for (auto it = m.KeptPipelines.begin(); it != m.KeptPipelines.end();) {
                    if (it->second.VertexKey != draw.VertexShaderKey) { ++it; continue; }
                    auto job = std::make_shared<VrMotionState::Job>();
                    job->Key = it->first;
                    job->Vertex = program;
                    job->Bindings = it->second.Bindings;
                    job->Attributes = it->second.Attributes;
                    job->Topology = it->second.Topology;
                    job->Source = VrMotionState::From::Kept;
                    again.push_back(std::move(job));
                    it = m.KeptPipelines.erase(it);
                }
                m.KeptDirty = true;
                size_t dropped = 0;
                for (auto it = m.Pipelines.begin(); it != m.Pipelines.end();) {
                    if (it->second->VertexKey != draw.VertexShaderKey) { ++it; continue; }
                    if (it->second->State.load(std::memory_order_acquire) == 1 && it->second->Pipeline != VK_NULL_HANDLE)
                        vkDestroyPipeline(mDevice, it->second->Pipeline, nullptr);
                    else
                        it->second->Discard.store(true);
                    it = m.Pipelines.erase(it);
                    ++dropped;
                }
                std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: vertex program %016llx changed since it was kept - "
                                     "%zu pipelines made again\n", static_cast<unsigned long long>(draw.VertexShaderKey), dropped);
            }
            program->SourceHash = hash;
            program->Source = std::move(variant.Source);
        }
        // A stale program's kept pipelines asked for again, then the recipes'
        for (auto& job : again) {
            m.Ask(std::move(job), false);
            mVrMotionAheadQueued.fetch_add(1U);
        }
        if (program->Usable) {
            VrMotionDerive(draw.VertexShaderKey);
            m.KeptQueued = false;   // Kept pipelines of a program the file had no compiled copy of
            VrMotionQueueKept();
        }
    }
    return program->Usable;
}

// One of the eyes' scene draws the pass does not draw (the cinema's, the two-pass eyes'): its vertex program's
// pipelines asked for at its first sight, ahead of the pass's draws
void GfxRenderingAPIVulkan::VrMotionSee(const GfxNativePicaDrawView& draw) {
    VkExtent2D inner{}, margin{};
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    if (!VrVulkan::MotionWanted(&inner, &margin, &depthFormat)) return;
    if (mVrMotion == nullptr) mVrMotion = new VrMotionState();
    auto& m = *mVrMotion;
    if (m.Failed || !VrMotionEnsurePass(depthFormat)) return;
    if (const auto found = m.Programs.find(draw.VertexShaderKey); found != m.Programs.end() && found->second->Seen) return;
    if (!draw.TemporalVertexProgram.ValidFor(draw.VertexShaderSource) || draw.VertexUniformBytes.empty()) return;
    VrMotionQueueKept();
    VrMotionFirstSight(draw);
}

void GfxRenderingAPIVulkan::VrMotionNoteFields(const Vr::Fov& drawn, const Vr::Fov* fields, bool flipped) {
    if (mVrMotion == nullptr) return;
    mVrMotion->Drawn = drawn;
    mVrMotion->Fields[0] = fields != nullptr ? fields[0] : drawn;
    mVrMotion->Fields[1] = fields != nullptr ? fields[1] : drawn;
    mVrMotion->Flipped = flipped;
    mVrMotion->FieldsValid = true;
}

void GfxRenderingAPIVulkan::VrMotionNote(const GfxNativePicaDrawView& draw, VkBuffer geometry,
                                         std::span<const std::pair<uint32_t, VkDeviceSize>> bindingOffsets,
                                         VkDeviceSize indexOffset, uint32_t indexCount) {
    VkExtent2D inner{}, margin{};
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    if (!VrVulkan::MotionWanted(&inner, &margin, &depthFormat)) return;
    if (mVrMotion == nullptr) mVrMotion = new VrMotionState();
    auto& m = *mVrMotion;
    if (m.Failed || !VrMotionEnsurePass(depthFormat)) return;
    VrMotionQueueKept();
    if (m.NotedFrame != mFrameCounter) {
        // A picture's draws not drawn by VrMotionDraw - a frame that ended early - are forgotten
        m.Draws.clear();
        m.Bytes.clear();
        m.NotedFrame = mFrameCounter;
        m.FieldsValid = false;
        ++m.Pictures;
        // A cut (a recentre: the view jumps): no motion of its own for this picture's draws
        const uint64_t recentres = Vr::RecentreCount();
        m.Cut = recentres != m.Recentres;
        m.Recentres = recentres;
    }
    // Opaque scene draws only: the eyes' perspective draws that replace what is behind them, with depth
    if (draw.FragmentOperationMode != 0U || !draw.DepthTestEnabled || !draw.DepthWriteEnabled ||
        !Renderer3ds::PicaBlendReplacesDestination(draw.Blend) || draw.AlphaTestEnabled ||
        !draw.TemporalVertexProgram.ValidFor(draw.VertexShaderSource) || draw.VertexUniformBytes.empty() ||
        draw.VertexBindings.size() > kMaxBindings || draw.VertexAttributes.size() > kMaxAttributes ||
        bindingOffsets.size() > kMaxBindings || (indexCount == 0U && draw.VertexCount == 0U))
        return;
    ++m.NotedDraws;
    if (!VrMotionFirstSight(draw)) {
        ++m.LeftOut;
        return;
    }
    const std::shared_ptr<VrMotionState::Program> program = m.Programs.find(draw.VertexShaderKey)->second;
    // The pipeline: the vertex program and its layout - made ahead of play, or now, first in the queue
    const uint64_t key = MotionPipelineKey(draw.VertexShaderKey, static_cast<uint64_t>(draw.Topology), draw.VertexBindings,
                                           draw.VertexAttributes);
    auto found = m.Pipelines.find(key);
    if (found == m.Pipelines.end()) {
        auto job = std::make_shared<VrMotionState::Job>();
        job->Key = key;
        job->Vertex = program;
        job->Topology = ToNativeVkTopology(draw.Topology);
        job->Source = VrMotionState::From::Play;
        if (!MotionVertexInput(mPhysicalDevice, draw.VertexBindings, draw.VertexAttributes, job->Bindings, job->Attributes)) {
            auto entry = std::make_shared<VrMotionState::PipelineEntry>();
            entry->State.store(2);
            entry->VertexKey = draw.VertexShaderKey;
            found = m.Pipelines.emplace(key, entry).first;
        } else {
            ++m.MetInPlay;
            // Said each time: none should come once the recipes and the kept ones have been made
            std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipeline met in play: %016llx (vertex program %016llx, %zu "
                                 "bindings, %zu attributes, topology %d) - made in the background, its draws left out meanwhile\n",
                         static_cast<unsigned long long>(key), static_cast<unsigned long long>(draw.VertexShaderKey),
                         job->Bindings.size(), job->Attributes.size(), static_cast<int>(job->Topology));
            m.Ask(std::move(job), true);
            found = m.Pipelines.find(key);
            found->second->Asked = true;
        }
    }
    if (!found->second->Asked) {
        found->second->Asked = true;
        if (found->second->State.load(std::memory_order_acquire) == 0) ++m.AheadLate;   // Asked for, not made yet
    }
    if (found->second->State.load(std::memory_order_acquire) == 2) {
        ++m.LeftOut;
        return;
    }
    // The uniforms: each eye's, and the same draw's of the picture before (else its own: no motion of its own)
    const auto left = draw.VertexUniformBytes;
    const auto right = draw.StereoVertexUniformBytes.empty() ? left : draw.StereoVertexUniformBytes;
    std::span<const uint8_t> leftBefore = left, rightBefore = right;
    // What the eyes share: this picture's and, where the draw was in it, the one before's
    float shift[3] = {};
    const bool shared = EyeShift(left, right, shift) &&
                        (left.data() == right.data() || ProjectsViewPoints(draw.TemporalVertexProgram.Hooks));
    bool sharedBefore = shared;
    MotionPush::Eyes eyes;
    std::memcpy(eyes.Current, shift, sizeof(shift));
    std::memcpy(eyes.Previous, shift, sizeof(shift));
    auto identity = draw.Composition.TemporalIdentity;
    // The scenery the host adds (the town's pieces, the solid models, the backdrops) has no temporal identity: it
    // stands still in the world and is known by its geometry, drawn once a picture. Without one it would be handed
    // over as standing still in the view, and stay behind in the headset's own pictures whenever the view moves.
    const bool byGeometry = !identity.Available() && draw.GeometryIdentityAvailable && draw.GeometryIdentity != 0U;
    if (byGeometry) identity = {kSceneryOwner, draw.GeometryIdentity, draw.GeometryContentVersion + 1U, 0U, 1U};
    VrMotionState::Seen* seen = nullptr;
    if (identity.Available()) {
        seen = &m.History[identity];
        if (byGeometry && seen->Frame == mFrameCounter) seen->Several = true;
        if (!seen->Several && seen->Frame + 1U == mFrameCounter && seen->Program == draw.CanonicalVertexProgramId &&
            seen->Left.size() == left.size() && seen->Right.size() == right.size() &&
            !m.Cut && Vr::gSceneChangeNs.load() < std::chrono::steady_clock::now().time_since_epoch().count() - 200000000LL) {
            leftBefore = seen->Left;
            rightBefore = seen->Right;
            sharedBefore = seen->Shared;
            std::memcpy(eyes.Previous, seen->Shift, sizeof(shift));
            ++m.Matched;
        }
    }
    VrMotionState::Draw noted;
    noted.PipelineKey = key;
    noted.Geometry = geometry;
    noted.BindingCount = static_cast<uint32_t>(bindingOffsets.size());
    for (size_t index = 0; index < bindingOffsets.size(); ++index) noted.Bindings[index] = bindingOffsets[index];
    noted.IndexOffset = indexOffset;
    noted.IndexCount = indexCount;
    noted.BaseVertex = draw.BaseVertex;
    noted.VertexCount = draw.VertexCount;
    noted.UniformFirst = m.Bytes.size();
    noted.UniformSize = static_cast<uint32_t>(left.size());
    noted.Shared = shared && sharedBefore;
    if (noted.Shared) noted.Eyes = eyes;
    noted.Eyes.Only = kBothEyes;
    for (const auto part : {left, leftBefore}) m.Bytes.insert(m.Bytes.end(), part.begin(), part.end());
    if (!noted.Shared)
        for (const auto part : {right, rightBefore}) m.Bytes.insert(m.Bytes.end(), part.begin(), part.end());
    m.Draws.push_back(noted);
    if (seen != nullptr) {
        seen->Frame = mFrameCounter;
        seen->Program = draw.CanonicalVertexProgramId;
        seen->Left.assign(left.begin(), left.end());
        seen->Right.assign(right.begin(), right.end());
        seen->Shared = shared;
        std::memcpy(seen->Shift, shift, sizeof(shift));
    }
}

bool GfxRenderingAPIVulkan::VrMotionDraw(VkCommandBuffer commandBuffer, VkImage* motionColor, VkImage* motionDepth) {
    VkExtent2D inner{}, margin{};
    VkFormat depthFormat = VK_FORMAT_UNDEFINED;
    const bool wanted = VrVulkan::MotionWanted(&inner, &margin, &depthFormat);
    if (mVrMotion == nullptr) {
        if (!wanted) return false;
        mVrMotion = new VrMotionState();
    }
    auto& m = *mVrMotion;
    // As soon as the pass is wanted - before any draw - its pipelines kept from earlier starts are asked for
    if (wanted && !m.Failed && VrMotionEnsurePass(depthFormat)) VrMotionQueueKept();
    const bool picture = m.NotedFrame == mFrameCounter && m.FieldsValid && !m.Draws.empty();
    // The history keeps only what the last few pictures drew
    if ((mFrameCounter & 63U) == 0U)
        std::erase_if(m.History, [&](const auto& item) { return item.second.Frame + 8U < mFrameCounter; });
    if (!wanted || !picture || m.Failed) {
        m.Draws.clear();
        m.Bytes.clear();
        return false;
    }
    static const bool test = [] {
        const char* value = std::getenv("TRIAEVUM_VR_MOTION_TEST");
        return value != nullptr && value[0] == '1';
    }();
    const int slot = test ? kMotionTargets - 1 : VrVulkan::DirectDrawingSlot();
    if (slot < 0 || slot >= kMotionTargets) {
        m.Draws.clear();
        m.Bytes.clear();
        return false;
    }

    const auto fail = [&](const char* what) {
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pass: %s - off for the session (zero motion)\n", what);
        m.Failed = true;
        m.Draws.clear();
        m.Bytes.clear();
        return false;
    };
    const VkExtent2D whole{inner.width + 2U * margin.width, inner.height + 2U * margin.height};
    // The images, the pass and the layout: made the first time (afresh if the size or depth format changes)
    if (m.Whole.width != whole.width || m.Whole.height != whole.height || m.DepthFormat != depthFormat) {
        ::Fast::VrVulkan::DeviceWaitIdle(mDevice);   // With the headset queue held
        for (auto& target : m.Targets) {
            if (target.Framebuffer) vkDestroyFramebuffer(mDevice, target.Framebuffer, nullptr);
            if (target.ColorView) vkDestroyImageView(mDevice, target.ColorView, nullptr);
            if (target.DepthView) vkDestroyImageView(mDevice, target.DepthView, nullptr);
            if (target.Color) vkDestroyImage(mDevice, target.Color, nullptr);
            if (target.Depth) vkDestroyImage(mDevice, target.Depth, nullptr);
            if (target.ColorMemory) vkFreeMemory(mDevice, target.ColorMemory, nullptr);
            if (target.DepthMemory) vkFreeMemory(mDevice, target.DepthMemory, nullptr);
            target = {};
        }
        bool remade = false;
        if (m.RenderPass != VK_NULL_HANDLE && m.PassFormat != depthFormat) {
            // The pipelines were made for the old pass: made again
            std::scoped_lock lock(m.QueueMutex);
            if (m.Queue.empty() && !m.Working) {
                for (auto& [key, entry] : m.Pipelines)
                    if (entry->Pipeline != VK_NULL_HANDLE) vkDestroyPipeline(mDevice, entry->Pipeline, nullptr);
                m.Pipelines.clear();
                vkDestroyRenderPass(mDevice, m.RenderPass, nullptr);
                m.RenderPass = VK_NULL_HANDLE;
                remade = true;
            }
        }
        m.Whole = whole, m.Inner = inner, m.Margin = margin, m.DepthFormat = depthFormat;
        if (!VrMotionEnsurePass(depthFormat)) {
            m.Draws.clear();
            m.Bytes.clear();
            return false;
        }
        if (remade) {
            // Asked for again with the new pass: the kept ones and those of the programs drawn so far
            m.KeptQueued = false;
            VrMotionQueueKept();
            for (const auto& [key, program] : m.Programs)
                if (program->Seen && program->Usable) VrMotionDerive(key);
        }
    }
    // The slot's images, made the first time it is used: colour (RGBA16F) and depth, a layer an eye
    if (m.Targets[slot].Color == VK_NULL_HANDLE) {
        const auto makeImage = [&](VkFormat format, VkImageUsageFlags usage, VkImageAspectFlags aspect, VkImage* image,
                                   VkDeviceMemory* memory, VkImageView* view) {
            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.format = format;
            imageInfo.extent = {whole.width, whole.height, 1U};
            imageInfo.mipLevels = 1;
            imageInfo.arrayLayers = 2;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage = usage | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (vkCreateImage(mDevice, &imageInfo, nullptr, image) != VK_SUCCESS) return false;
            VkMemoryRequirements requirements{};
            vkGetImageMemoryRequirements(mDevice, *image, &requirements);
            VkMemoryAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocateInfo.allocationSize = requirements.size;
            allocateInfo.memoryTypeIndex = FindMemoryType(requirements.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (vkAllocateMemory(mDevice, &allocateInfo, nullptr, memory) != VK_SUCCESS) return false;
            vkBindImageMemory(mDevice, *image, *memory, 0);
            VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            viewInfo.image = *image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
            viewInfo.format = format;
            viewInfo.subresourceRange = {aspect, 0, 1, 0, 2};
            return vkCreateImageView(mDevice, &viewInfo, nullptr, view) == VK_SUCCESS;
        };
        const VkImageAspectFlags depthAspect = depthFormat == VK_FORMAT_D32_SFLOAT ? VK_IMAGE_ASPECT_DEPTH_BIT
                                                                                   : VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
        {
            auto& target = m.Targets[slot];
            if (!makeImage(VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT, VK_IMAGE_ASPECT_COLOR_BIT,
                           &target.Color, &target.ColorMemory, &target.ColorView) ||
                !makeImage(depthFormat, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, depthAspect, &target.Depth,
                           &target.DepthMemory, &target.DepthView))
                return fail("its images could not be made");
            const VkImageView views[2]{target.ColorView, target.DepthView};
            VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebufferInfo.renderPass = m.RenderPass;
            framebufferInfo.attachmentCount = 2;
            framebufferInfo.pAttachments = views;
            framebufferInfo.width = whole.width;
            framebufferInfo.height = whole.height;
            framebufferInfo.layers = 1;   // The views name the layers
            if (vkCreateFramebuffer(mDevice, &framebufferInfo, nullptr, &target.Framebuffer) != VK_SUCCESS)
                return fail("its framebuffer could not be made");
        }
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pass: %u x %u an eye (%u x %u named, margin %u, %u), depth format %d, "
                             "images made for slot %d\n", whole.width, whole.height, inner.width, inner.height, margin.width, margin.height,
                     static_cast<int>(depthFormat), slot);
    }

    // Only the current slot's pool and buffer are in scope. No set may outlive its pool reset.
    const bool reuse = MotionReuse();
    const bool measure = reuse || MotionTraceLevel() > 0;
    const auto recordAt = measure ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
    auto& uniforms = m.Uniforms[mCurrentFrame];
    const VkDeviceSize align = std::max<VkDeviceSize>(mUniformBufferAlignment, 16U);
    VkDeviceSize need = 0;
    for (const auto& noted : m.Draws)
        need += (noted.Shared ? 2U : 4U) * ((noted.UniformSize + align - 1U) & ~(align - 1U));
    if (uniforms.Size < need) {
        if (uniforms.Buffer != VK_NULL_HANDLE) {
            ::Fast::VrVulkan::DeviceWaitIdle(mDevice);   // With the headset queue held
            DestroyBuffer(uniforms);
        }
        uniforms = CreateBuffer(std::max<VkDeviceSize>(need * 2U, 1U << 20U), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, true);
        if (uniforms.Buffer == VK_NULL_HANDLE || uniforms.Mapped == nullptr) return fail("no uniform buffer");
    }
    vkResetDescriptorPool(mDevice, m.Pools[mCurrentFrame], 0);
    // Keep descriptor ranges exact. Most shaders use the same uniform block size.
    // If there are more sizes, fall back to a new set for the excess draws.
    struct SetForSize {
        uint32_t Size;
        VkDescriptorSet Set;
    };
    std::array<SetForSize, 8> bySize;
    size_t sizes = 0;
    const auto allocate = [&](uint32_t size, VkDeviceSize current, VkDeviceSize previous) {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool = m.Pools[mCurrentFrame];
        info.descriptorSetCount = 1;
        info.pSetLayouts = &m.SetLayout;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(mDevice, &info, &set) != VK_SUCCESS) return VkDescriptorSet{};
        const VkDescriptorBufferInfo buffers[2]{{uniforms.Buffer, current, size}, {uniforms.Buffer, previous, size}};
        VkWriteDescriptorSet writes[2]{};
        for (int part = 0; part < 2; ++part) {
            writes[part].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[part].dstSet = set;
            writes[part].dstBinding = part == 0 ? 0U : 6U;
            writes[part].descriptorCount = 1;
            writes[part].descriptorType = reuse ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC
                                               : VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
            writes[part].pBufferInfo = &buffers[part];
        }
        vkUpdateDescriptorSets(mDevice, 2, writes, 0, nullptr);
        if (measure) ++m.MotionSets;
        return set;
    };

    // The push constants, each eye's: the atlas's clip space to the eye's field of view's
    MotionPush push;
    const float nearUnits = VrVulkan::kWarpNearMetres * Vr::UnitsPerMetre();
    for (int eye = 0; eye < 2; ++eye) {
        const float L = std::tan(m.Drawn.Left), R = std::tan(m.Drawn.Right), U = std::tan(m.Drawn.Up), D = std::tan(m.Drawn.Down);
        const auto& field = m.Fields[eye];
        const float l = std::tan(field.Left), r = std::tan(field.Right), u = std::tan(field.Up), d = std::tan(field.Down);
        // across: tan = (L+R)/2 +- (R-L)/2 * atlas y (the other way when flipped); up: tan = (U+D)/2 + (U-D)/2 * atlas x
        const float a0 = 0.5F * (L + R), a1 = (m.Flipped ? -0.5F : 0.5F) * (R - L);
        const float b0 = 0.5F * (U + D), b1 = 0.5F * (U - D);
        // the eye's x (-1 at its left) and y (-1 at its top, the image's first row)
        push.AcrossFromAtlasY[eye * 2] = 2.0F * a1 / (r - l);
        push.AcrossFromAtlasY[eye * 2 + 1] = (2.0F * a0 - r - l) / (r - l);
        push.UpFromAtlasX[eye * 2] = -2.0F * b1 / (u - d);
        push.UpFromAtlasX[eye * 2 + 1] = (u + d - 2.0F * b0) / (u - d);
    }
    push.Depth[0] = nearUnits;
    // The vectors' y points down, along the image's rows. Pointing up (GL's, as TimeSplitters 2 VR has it), the
    // made frames put the bow's and the slingshot's aim marker too high.
    push.Depth[1] = 1.0F;
    push.Depth[2] = static_cast<float>(inner.width) / static_cast<float>(whole.width);
    push.Depth[3] = static_cast<float>(inner.height) / static_cast<float>(whole.height);

    const auto& target = m.Targets[slot];
    VkClearValue clears[2]{};
    clears[1].depthStencil = {VrVulkan::kWarpFarDepth, 0U};
    VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    begin.renderPass = m.RenderPass;
    begin.framebuffer = target.Framebuffer;
    begin.renderArea = {{0, 0}, whole};
    begin.clearValueCount = 2;
    begin.pClearValues = clears;
    vkCmdBeginRenderPass(commandBuffer, &begin, VK_SUBPASS_CONTENTS_INLINE);
    PassMap::Pass("SpaceWarp motion", begin.renderArea.extent.width, begin.renderArea.extent.height,
                  begin.renderArea.extent.width, begin.renderArea.extent.height, PassMap::Op::Clear, PassMap::Op::Store,
                  PassMap::Op::Clear, PassMap::Op::Store);
    uint8_t* mapped = static_cast<uint8_t*>(uniforms.Mapped);
    VkDeviceSize used = 0;
    VkPipeline bound = VK_NULL_HANDLE;
    const VkViewport viewport{0.0F, 0.0F, static_cast<float>(whole.width), static_cast<float>(whole.height), 0.0F, 1.0F};
    const VkRect2D scissor{{0, 0}, whole};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
    push.Draw.Only = kBothEyes;
    vkCmdPushConstants(commandBuffer, m.Layout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(MotionPush), &push);
    const auto pushEyes = [&](const MotionPush::Eyes& eyes) {
        if (eyes == push.Draw) return;
        push.Draw = eyes;
        vkCmdPushConstants(commandBuffer, m.Layout, VK_SHADER_STAGE_VERTEX_BIT, offsetof(MotionPush, Draw),
                           sizeof(MotionPush::Eyes), &push.Draw);
    };
    for (const auto& noted : m.Draws) {
        const auto entry = m.Pipelines.find(noted.PipelineKey);
        if (entry == m.Pipelines.end() || entry->second->State.load(std::memory_order_acquire) != 1) {
            ++m.NotReady;
            continue;
        }
        const VkPipeline pipeline = entry->second->Pipeline;
        if (pipeline != bound) {
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
            bound = pipeline;
        }
        for (uint32_t index = 0; index < noted.BindingCount; ++index)
            vkCmdBindVertexBuffers(commandBuffer, noted.Bindings[index].first, 1, &noted.Geometry,
                                   &noted.Bindings[index].second);
        if (noted.IndexCount != 0U)
            vkCmdBindIndexBuffer(commandBuffer, noted.Geometry, noted.IndexOffset, VK_INDEX_TYPE_UINT16);
        // Once for both eyes, or once for each with its own uniforms
        const int turns = noted.Shared ? 1 : 2;
        bool drawn = false;
        for (int turn = 0; turn < turns; ++turn) {
            auto eyes = noted.Eyes;
            if (!noted.Shared) eyes.Only = static_cast<float>(turn);
            pushEyes(eyes);
            // The current and the previous uniforms
            VkDeviceSize offsets[2];
            for (int part = 0; part < 2; ++part) {
                const size_t source = noted.UniformFirst + static_cast<size_t>(turn * 2 + part) * noted.UniformSize;
                offsets[part] = used;
                std::memcpy(mapped + used, m.Bytes.data() + source, noted.UniformSize);
                used += (noted.UniformSize + align - 1U) & ~(align - 1U);
            }
            VkDescriptorSet set = VK_NULL_HANDLE;
            uint32_t dynamic[2]{};
            // Vulkan dynamic offsets are 32-bit and ordered by binding, 0 then 6.
            // For larger buffers use the original full-width base and zero dynamic offsets.
            if (reuse && offsets[1] <= UINT32_MAX) {
                for (size_t i = 0; i < sizes; ++i) {
                    if (bySize[i].Size == noted.UniformSize) {
                        set = bySize[i].Set;
                        break;
                    }
                }
                if (set == VK_NULL_HANDLE) {
                    set = allocate(noted.UniformSize, 0, 0);
                    if (set != VK_NULL_HANDLE && sizes < bySize.size()) bySize[sizes++] = {noted.UniformSize, set};
                }
                dynamic[0] = static_cast<uint32_t>(offsets[0]);
                dynamic[1] = static_cast<uint32_t>(offsets[1]);
            } else {
                set = allocate(noted.UniformSize, offsets[0], offsets[1]);
            }
            if (set == VK_NULL_HANDLE) break;
            vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m.Layout, 0, 1, &set,
                                    reuse ? 2U : 0U, reuse ? dynamic : nullptr);
            if (measure) ++m.MotionBinds;
            if (noted.IndexCount != 0U)
                vkCmdDrawIndexed(commandBuffer, noted.IndexCount, 1, 0, noted.BaseVertex, 0);
            else
                vkCmdDraw(commandBuffer, noted.VertexCount, 1, 0, 0);
            drawn = true;
        }
        m.DrawnCount += drawn ? 1U : 0U;
        m.DrawnTwice += drawn && !noted.Shared ? 1U : 0U;
    }
    vkCmdEndRenderPass(commandBuffer);
    if (measure) {
        ++m.MotionRecords;
        m.MotionRecordUs += static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - recordAt).count());
    }
    *motionColor = target.Color;
    *motionDepth = target.Depth;

    // The PC dump (TRIAEVUM_VR_MOTION_DUMP=<folder>, every TRIAEVUM_VR_MOTION_DUMP_EVERY pictures, 300): the vectors
    // as colour (x red, y green, 0.5 grey: still; 1/8 of the view a step) beside the depth as grey, both eyes
    static const char* dumpFolder = std::getenv("TRIAEVUM_VR_MOTION_DUMP");
    static const uint64_t dumpEvery = [] {
        const char* value = std::getenv("TRIAEVUM_VR_MOTION_DUMP_EVERY");
        return value != nullptr ? std::max<uint64_t>(1U, std::strtoull(value, nullptr, 10)) : 300U;
    }();
    if (dumpFolder != nullptr) {
        auto& readback = m.Readback[mCurrentFrame];
        const uint32_t width = whole.width * 2U, height = whole.height;
        const VkDeviceSize colorBytes = VkDeviceSize(width) * height * 8U, depthBytes = VkDeviceSize(width) * height * 4U;
        // What this slot read the frame before last, written out now that its fence has passed
        if (m.ReadbackFrame[mCurrentFrame] != 0U && readback.Mapped != nullptr) {
            const auto* half = static_cast<const uint16_t*>(readback.Mapped);
            const auto* depth = reinterpret_cast<const uint32_t*>(static_cast<const uint8_t*>(readback.Mapped) + colorBytes);
            const auto toFloat = [](uint16_t value) {
                const uint32_t sign = (value & 0x8000U) << 16U, exponent = (value >> 10U) & 0x1FU, mantissa = value & 0x3FFU;
                uint32_t bits = 0;
                if (exponent == 0U) bits = sign;
                else if (exponent == 31U) bits = sign | 0x7F800000U | (mantissa << 13U);
                else bits = sign | ((exponent + 112U) << 23U) | (mantissa << 13U);
                float out;
                std::memcpy(&out, &bits, sizeof(out));
                return out;
            };
            std::vector<uint8_t> rgba(size_t(width) * height * 2U * 4U);
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x) {
                    const size_t source = size_t(y) * width + x;
                    uint8_t* motionOut = &rgba[(size_t(y) * width * 2U + x) * 4U];
                    uint8_t* depthOut = &rgba[(size_t(y) * width * 2U + width + x) * 4U];
                    for (int axis = 0; axis < 3; ++axis) {
                        const float value = axis < 2 ? toFloat(half[source * 4U + axis]) : 0.0F;
                        motionOut[axis] = static_cast<uint8_t>(std::clamp(128.0F + value * 4.0F * 127.0F, 0.0F, 255.0F));
                    }
                    motionOut[3] = 255;
                    float depthValue = 1.0F;
                    if (depthFormat == VK_FORMAT_D32_SFLOAT) std::memcpy(&depthValue, &depth[source], sizeof(float));
                    else depthValue = static_cast<float>(depth[source] & 0xFFFFFFU) / 16777215.0F;
                    // 1 - near / w: the near part bright, far dark, nothing drawn black
                    const uint8_t grey = depthValue >= 1.0F ? 0U
                        : static_cast<uint8_t>(std::clamp(255.0F * (1.0F - std::sqrt(std::max(0.0F, depthValue))) * 4.0F, 24.0F, 255.0F));
                    depthOut[0] = depthOut[1] = depthOut[2] = grey;
                    depthOut[3] = 255;
                }
            std::error_code ignored;
            std::filesystem::create_directories(dumpFolder, ignored);
            char name[64];
            std::snprintf(name, sizeof(name), "/vr_motion_%06llu.png", static_cast<unsigned long long>(m.ReadbackFrame[mCurrentFrame]));
            const bool written = VrVulkan::WriteDumpPng(std::string(dumpFolder) + name, rgba.data(), width * 2U, height);
            std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion dump %s%s (picture %llu)\n", written ? "written: " : "FAILED: ",
                         name + 1, static_cast<unsigned long long>(m.ReadbackFrame[mCurrentFrame]));
            m.ReadbackFrame[mCurrentFrame] = 0U;
        }
        if (m.Pictures % dumpEvery == 0U || VrVulkan::TakeMotionDumpAsk()) {
            if (readback.Buffer == VK_NULL_HANDLE) readback = CreateReadbackBuffer(colorBytes + depthBytes, &m.ReadbackCoherent[mCurrentFrame]);
            if (readback.Buffer != VK_NULL_HANDLE) {
                VkBufferImageCopy regions[2][2]{};   // Colour and depth; the eyes side by side
                for (uint32_t kind = 0; kind < 2U; ++kind)
                    for (uint32_t eye = 0; eye < 2U; ++eye) {
                        auto& region = regions[kind][eye];
                        region.bufferOffset = (kind != 0U ? colorBytes : 0U) +
                                              VkDeviceSize(eye) * whole.width * (kind != 0U ? 4U : 8U);
                        region.bufferRowLength = width;
                        region.imageSubresource = {kind != 0U ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT)
                                                              : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT), 0, eye, 1};
                        region.imageExtent = {whole.width, height, 1};
                    }
                vkCmdCopyImageToBuffer(commandBuffer, target.Color, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Buffer, 2, regions[0]);
                vkCmdCopyImageToBuffer(commandBuffer, target.Depth, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback.Buffer, 2, regions[1]);
                VkBufferMemoryBarrier barrier{VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER};
                barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
                barrier.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
                barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                barrier.buffer = readback.Buffer;
                barrier.size = VK_WHOLE_SIZE;
                vkCmdPipelineBarrier(commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1,
                                     &barrier, 0, nullptr);
                m.ReadbackFrame[mCurrentFrame] = m.Pictures;
            }
        }
    }

    const auto now = std::chrono::steady_clock::now();
    if (now - m.Told >= std::chrono::seconds(10)) {
        std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pass (10 s): %llu pictures, %llu opaque draws noted, %llu with the "
                             "picture before's (%.0f%%), %llu drawn (%llu of them once for each eye), %llu waiting for their pipeline, "
                             "%llu left out; %zu pipelines\n",
                     static_cast<unsigned long long>(m.Pictures), static_cast<unsigned long long>(m.NotedDraws),
                     static_cast<unsigned long long>(m.Matched),
                     m.NotedDraws != 0U ? 100.0 * static_cast<double>(m.Matched) / static_cast<double>(m.NotedDraws) : 0.0,
                     static_cast<unsigned long long>(m.DrawnCount), static_cast<unsigned long long>(m.DrawnTwice),
                     static_cast<unsigned long long>(m.NotReady),
                     static_cast<unsigned long long>(m.LeftOut), m.Pipelines.size());
        // Where its pipelines came from, when that changes: made ahead of play (from the recipes at a vertex program's
        // first draw, kept from earlier starts), or met in play (no recipe had them: made then, draws left out meanwhile)
        const uint64_t made = m.MadeAhead.load() + m.MadeInPlay.load();
        if (made + m.MetInPlay + m.AheadLate != m.ToldPipelines) {
            m.ToldPipelines = made + m.MetInPlay + m.AheadLate;
            std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion pipelines: %llu made (%llu ahead of play - %llu asked for from the "
                                 "recipes, %llu kept from earlier starts; %llu in play), %llu compiled by the driver, %llu vertex "
                                 "programs compiled, %llu failed; motion pipelines met in play %llu, made ahead but not ready at "
                                 "their first draw %llu\n",
                         static_cast<unsigned long long>(made), static_cast<unsigned long long>(m.MadeAhead.load()),
                         static_cast<unsigned long long>(m.FromRecipes), static_cast<unsigned long long>(m.FromKept),
                         static_cast<unsigned long long>(m.MadeInPlay.load()), static_cast<unsigned long long>(m.DriverCompiled.load()),
                         static_cast<unsigned long long>(m.ProgramsCompiled.load()), static_cast<unsigned long long>(m.Failures.load()),
                         static_cast<unsigned long long>(m.MetInPlay), static_cast<unsigned long long>(m.AheadLate));
        }
        if (MotionTraceLevel() >= 1)
            std::fprintf(stderr, "TRIAEVUM_VR SpaceWarp motion fields (degrees l r u d): drawn %.1f %.1f %.1f %.1f, left eye %.1f %.1f "
                                 "%.1f %.1f, right eye %.1f %.1f %.1f %.1f, flipped %d\n",
                         m.Drawn.Left * 57.2958F, m.Drawn.Right * 57.2958F, m.Drawn.Up * 57.2958F, m.Drawn.Down * 57.2958F,
                         m.Fields[0].Left * 57.2958F, m.Fields[0].Right * 57.2958F, m.Fields[0].Up * 57.2958F, m.Fields[0].Down * 57.2958F,
                         m.Fields[1].Left * 57.2958F, m.Fields[1].Right * 57.2958F, m.Fields[1].Up * 57.2958F, m.Fields[1].Down * 57.2958F,
                         m.Flipped ? 1 : 0);
        m.Told = now;
        if (measure && m.MotionRecords) {
            std::fprintf(stderr, "TRIAEVUM_VR motion descriptors: reuse=%d pictures=%llu sets=%llu binds=%llu CPU record %.1f us/picture\n",
                         int(reuse), static_cast<unsigned long long>(m.MotionRecords),
                         static_cast<unsigned long long>(m.MotionSets), static_cast<unsigned long long>(m.MotionBinds),
                         static_cast<double>(m.MotionRecordUs) / static_cast<double>(m.MotionRecords));
            m.MotionSets = m.MotionBinds = m.MotionRecords = m.MotionRecordUs = 0;
        }
        m.NotedDraws = m.Matched = m.DrawnCount = m.DrawnTwice = m.NotReady = m.LeftOut = 0;
    }
    m.Draws.clear();
    m.Bytes.clear();
    return !test;
}

void GfxRenderingAPIVulkan::VrMotionDestroy() {
    if (mVrMotion == nullptr) return;
    auto& m = *mVrMotion;
    {
        std::scoped_lock lock(m.QueueMutex);
        m.Stop = true;
    }
    m.Wake.notify_all();
    if (m.Worker.joinable()) m.Worker.join();
    m.WriteKept();   // What was made since the queue was last empty
    for (auto& [key, entry] : m.Pipelines)
        if (entry->Pipeline != VK_NULL_HANDLE) vkDestroyPipeline(mDevice, entry->Pipeline, nullptr);
    for (auto& target : m.Targets) {
        if (target.Framebuffer) vkDestroyFramebuffer(mDevice, target.Framebuffer, nullptr);
        if (target.ColorView) vkDestroyImageView(mDevice, target.ColorView, nullptr);
        if (target.DepthView) vkDestroyImageView(mDevice, target.DepthView, nullptr);
        if (target.Color) vkDestroyImage(mDevice, target.Color, nullptr);
        if (target.Depth) vkDestroyImage(mDevice, target.Depth, nullptr);
        if (target.ColorMemory) vkFreeMemory(mDevice, target.ColorMemory, nullptr);
        if (target.DepthMemory) vkFreeMemory(mDevice, target.DepthMemory, nullptr);
    }
    for (auto& buffer : m.Uniforms)
        if (buffer.Buffer != VK_NULL_HANDLE) DestroyBuffer(buffer);
    for (auto& buffer : m.Readback)
        if (buffer.Buffer != VK_NULL_HANDLE) DestroyBuffer(buffer);
    for (auto pool : m.Pools)
        if (pool != VK_NULL_HANDLE) vkDestroyDescriptorPool(mDevice, pool, nullptr);
    if (m.Fragment) vkDestroyShaderModule(mDevice, m.Fragment, nullptr);
    if (m.Layout) vkDestroyPipelineLayout(mDevice, m.Layout, nullptr);
    if (m.SetLayout) vkDestroyDescriptorSetLayout(mDevice, m.SetLayout, nullptr);
    if (m.RenderPass) vkDestroyRenderPass(mDevice, m.RenderPass, nullptr);
    delete mVrMotion;
    mVrMotion = nullptr;
}

} // namespace Fast

#endif
