// Which compiled programs a pipeline layout can hold (fast/renderer3ds/pica_spirv_bindings.h).
#include "fast/renderer3ds/pica_spirv_bindings.h"

#include <cstdlib>
#include <iostream>
#include <vector>

namespace {
void Require(bool value, const char* message) {
    if (value) return;
    std::cerr << "pica_spirv_bindings_tests: FAILED: " << message << '\n';
    std::exit(1);
}
// A module's header and the set and binding of each of its resources
struct Resource { uint32_t Set, Binding; };
std::vector<uint32_t> Module(std::initializer_list<Resource> resources) {
    std::vector<uint32_t> words{0x07230203U, 0x00010000U, 0U, 100U, 0U, 0x00020011U, 1U};
    uint32_t id = 10U;
    for (const auto& resource : resources) {
        words.insert(words.end(), {(4U << 16U) | 71U, id, 34U, resource.Set, (4U << 16U) | 71U, id, 33U, resource.Binding});
        ++id;
    }
    words.insert(words.end(), {(4U << 16U) | 71U, id, 30U, 27U});   // An input's location is no binding
    return words;
}
} // namespace

int main() {
    using Fast::Renderer3ds::PicaSpirvBindingsWithin;
    const std::vector<uint32_t> layout{0U, 1U, 4U, 26U};
    Require(PicaSpirvBindingsWithin(Module({}), layout), "a program without resources");
    Require(PicaSpirvBindingsWithin(Module({{0U, 1U}, {0U, 26U}}), layout), "every binding is the layout's");
    Require(!PicaSpirvBindingsWithin(Module({{0U, 1U}, {0U, 27U}}), layout), "a binding above the layout's last");
    Require(!PicaSpirvBindingsWithin(Module({{0U, 2U}}), layout), "a binding in a gap of the layout");
    Require(!PicaSpirvBindingsWithin(Module({{1U, 1U}}), layout), "another descriptor set");
    Require(!PicaSpirvBindingsWithin(Module({{0U, 1U}}), {}), "an empty layout");
    Require(!PicaSpirvBindingsWithin({}, layout), "no module");
    Require(!PicaSpirvBindingsWithin(std::vector<uint32_t>{1U, 2U, 3U, 4U, 5U, 6U}, layout), "not SPIR-V");
    auto cut = Module({{0U, 1U}});
    cut.push_back((4U << 16U) | 71U);   // An instruction of four words with only its first
    Require(!PicaSpirvBindingsWithin(cut, layout), "a cut-off module");
    std::cout << "pica_spirv_bindings_tests: ok\n";
    return 0;
}
