#pragma once

// The OpenXR session of the Vulkan backend (VR mode, include/fast/vr/vr_head.h).
//
// XR_KHR_vulkan_enable2: the runtime creates the Vulkan instance and device from the backend's own
// create infos, on the physical device it names, so its swapchain images live on the renderer's
// device. The device gets one extra queue of the graphics family that only the headset thread
// uses (the session's binding queue): runtimes submit to the binding queue inside their frame
// calls, so no queue is shared with the renderer's threads.
//
// Each presented frame's picture is copied, at the end of the frame's command buffer, into a held
// image, with the head pose and frustum it was drawn with, and the 3DS lower screen into a held
// image of its own; the frame's submission signals a timeline semaphore. The headset thread runs
// the session's frame loop at the display's rate: it copies the newest completed held images into
// the OpenXR swapchains, submits the picture as a projection layer at the pose it was drawn with
// (the runtime reprojects it to where the head is when it shows) and the lower screen as a quad
// over the left wrist (the left controller's aim pose) or below the view.
//
// The fake headset (TRIAEVUM_VR_FAKE=1) runs the same copies on the renderer's queue without a
// session; TRIAEVUM_VR_DUMP=<folder> then writes the held pictures as PNG files once, at render
// frame TRIAEVUM_VR_DUMP_FRAME (default 1800), to check them without a headset.

#ifdef ENABLE_OOT3D_VULKAN

#include <vulkan/vulkan.h>

#include "fast/vr/vr_head.h"

#include <cstdint>
#include <string>

namespace Fast::VrVulkan {

// The OpenXR runtime creates the Vulkan objects (a real headset, not the fake one).
[[nodiscard]] bool Enabled();
VkResult CreateInstance(const VkInstanceCreateInfo* createInfo, VkInstance* instance);
// The physical device the headset is attached to (VK_NULL_HANDLE: none).
VkPhysicalDevice PhysicalDevice(VkInstance instance);
VkResult CreateDevice(VkPhysicalDevice physicalDevice, const VkDeviceCreateInfo* createInfo,
                      VkDevice* device);
// The device exists: creates the session on the extra queue and starts the headset thread.
void Bind(VkInstance instance, VkPhysicalDevice physicalDevice, VkDevice device,
          uint32_t queueFamily, uint32_t queueIndex);
// The fake headset: the held copies without a session (the renderer's queue for the dump).
void BindFake(VkPhysicalDevice physicalDevice, VkDevice device, VkQueue renderQueue,
              uint32_t queueFamily);

// At the end of a frame (render thread, the frame's command buffer still recording): copies the
// region of the presented image into a held image. On true the frame's final submission signals
// the held image's timeline value (TakePendingSignal). A cinema frame (Fast::Vr::RenderCinema)
// tells where in the region its 16:9 picture is, which the headset shows on the cinema screen.
// Dynamic resolution: where each eye's drawn part is on the canvas this frame (the scan-out; the next
// RecordFrameCopy gives them to its held picture, the headset's projection views take them as imageRect).
// Not called: the picture's two halves. With `fields` (Fast::Vr::EyeCrop), each part is only what its eye
// sees, shown over that eye's own field of view (else the picture's frustum).
void NotePictureParts(const VkRect2D parts[2], const Fast::Vr::Fov* fields = nullptr);
bool RecordFrameCopy(VkCommandBuffer command, VkImage source, VkFormat format,
                     VkImageLayout sourceLayout, VkOffset2D offset, VkExtent2D extent,
                     const VkRect2D* cinemaPicture = nullptr);
// The same for the lower screen's display image (the whole image, left in sourceLayout).
bool RecordLowerScreenCopy(VkCommandBuffer command, VkImage source, VkFormat format,
                           VkImageLayout sourceLayout, VkExtent2D extent);
// The HUD panel (Fast::Vr::HudExtent): an image of its own that the host's UI (the HUD, its menus)
// is drawn into by the overlay render pass instead of the picture. The pass takes the colour from
// PRESENT_SRC and leaves it there, and a depth attachment whose contents it does not keep.
bool HudCreate(VkDevice device, VkFormat colorFormat, VkFormat depthFormat, VkRenderPass overlayPass);
void HudDestroy();
// The HUD's framebuffer for the overlay render pass and its size; false: no HUD panel.
// In the cinema the HUD stays in the picture: only ImGui (`imgui`) takes the panel, while a menu
// is open (the settings window, on the menu panel).
bool HudFramebuffer(VkFramebuffer* framebuffer, VkExtent2D* extent, bool imgui = false);
// The HUD's colour image, for the scanout of the game's own UI (eye 2) onto it.
bool HudImage(VkImage* image, VkImageView* view, VkFormat* format, VkExtent2D* extent);
// The HUD panel's part of the HUD image (its top; the item wheel's square is below it).
bool HudPanelExtent(VkExtent2D* extent);
// Render thread: a dialogue page's larger copy is in the HUD image, at this place (pixels) and this many times larger
// than on the panel, where its corner is at `panelX`, `panelY`. Until the image is next cleared.
void NoteHudWords(float x, float y, float width, float height, float scale, float panelX, float panelY);
// Render thread, at the start of a frame's command buffer (outside a render pass): clears the
// HUD to transparent and leaves it in PRESENT_SRC for the overlay pass.
void HudBeginFrame(VkCommandBuffer command);
// At the end of a frame: copies the HUD into its held image for the headset's quad.
bool RecordHudCopy(VkCommandBuffer command);
// The timeline signal the next frame submission must add (render thread); false: none.
bool TakePendingSignal(VkSemaphore* signal, uint64_t* value);
// Render thread, before a frame's copies: the TRIAEVUM_VR_DUMP check.
void DebugDump();

// The window mirror of the eye canvas (VR canvas mode): a swapchain on the window's surface that
// shows the canvas's left eye after each frame: the part of its view with the window's shape, round the point
// straight ahead, filling the window (the cinema screen's picture whole, fitted inside it).
bool MirrorCreate(VkPhysicalDevice physicalDevice, VkDevice device, VkSurfaceKHR surface,
                  VkSurfaceFormatKHR format, VkPresentModeKHR presentMode, VkExtent2D extent,
                  uint32_t imageCount, uint32_t queueFamily, VkSurfaceTransformFlagBitsKHR transform);
void MirrorDestroy();
[[nodiscard]] VkExtent2D MirrorExtent();
// Render thread, after the frame's submission: the canvas region (left eye) into the window, then
// present. False: the mirror is out of date (recreate it with the swapchain). `canvasLayout`: the
// layout the canvas rests in (a picture drawn straight into a headset image: DirectRestLayout).
bool MirrorPresent(VkImage canvas, VkExtent2D region, VkQueue graphicsQueue, VkQueue presentQueue,
                   VkImageLayout canvasLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);

// The eyes' picture drawn straight into the headset's own images ("direct"). With the copies, a picture
// goes from the renderer's canvas into a held image and from there, on the headset's thread, into the
// headset's swapchain image: two copies of both eyes' picture for every picture. Here the renderer's
// canvas is a headset image: a few picture swapchains ("slots") are made once the session runs, the
// renderer adopts their images as its canvas targets, draws each picture's scan-out into the slot image
// it acquires for the frame and releases it after the frame's submission; the headset's thread names, in
// its projection layer, the slot whose picture is due - nothing is copied. A slot's swapchain is used by
// one thread at a time: the render thread acquires, waits for and releases an image only on a slot
// the headset's thread is not showing. The copies stay as the way without slots (before the session
// runs, a runtime without mutable-format swapchains); the fake headset's own plain images are slots
// too, so the renderer's side runs on a PC.
// On unless TRIAEVUM_VR_DIRECT=0. On the Quest 3 in play the copies hold 1.5 GB more GPU memory -
// the driver keeps 90 MB for each recorded copy of the picture - at the same speed (DirectEnabled).
// All on the render thread.
//
// The renderer made (or is about to make) a canvas of this format and size: slots of it are wanted
// (made on the headset's thread at its next frame; the fake headset's at once). {0, 0}: none.
void DirectWant(VkFormat format, VkExtent2D extent);
// The renderer holds no view of a slot image any more (before its swapchain's resources go).
void DirectDrop();
// The slots' images, for a canvas of this format and size: false when there are none (yet).
bool DirectAdopt(VkFormat format, VkExtent2D extent, uint32_t* count, VkImage* images, uint32_t capacity);
// Changes whenever slots were made or destroyed: the renderer makes its swapchain's resources anew.
[[nodiscard]] uint32_t DirectGeneration();
// Whether the slot images are in the sRGB form of the canvas's format: true for a headset's images (drawn
// through a view in the canvas's format), false for the fake headset's, which have the canvas's format
// itself. The window mirror picks its own format by this.
[[nodiscard]] bool DirectImagesSrgb();
// A frame begins: the adopted image (its index) this frame's canvas is; -1: none could be had (the
// renderer goes back to its own canvas and the copies).
int DirectBegin();
// The layout a slot image rests in between frames, and is in when DirectBegin gives it.
[[nodiscard]] VkImageLayout DirectRestLayout();
// At the frame's end, the canvas complete in PRESENT_SRC: leaves the image as the headset wants it
// and notes the picture (as RecordFrameCopy does). The frame's final submission signals its
// timeline value (TakePendingSignal).
bool DirectRecordEnd(VkCommandBuffer command, VkImage image, VkFormat format, VkExtent2D extent,
                     const VkRect2D* cinemaPicture = nullptr);
// After the frame's submission (and the window mirror's read): the image is released to the headset.
void DirectSubmitted();

// Application SpaceWarp's real motion vectors (the renderer's motion pass, gfx_vulkan_vr_motion.cpp): what the pass
// draws for the frame - each eye's image the runtime's recommended size (inner) with SpaceWarp's margin round it,
// its depth in the depth swapchains' format. False: none wanted now (zero motion: SpaceWarp off, vr.cfg
// spacewarp_motion 0, its images not made yet).
bool MotionWanted(VkExtent2D* inner, VkExtent2D* margin, VkFormat* depthFormat);
// SpaceWarp's depth is 1 - near / distance. Where nothing was drawn it holds the far limit's, a distance too and not
// infinity: the runtime works out the undrawn parts' movement from their depth.
inline constexpr float kWarpNearMetres = 0.05F;
inline constexpr float kWarpFarMetres = 1000.0F;
inline constexpr float kWarpFarDepth = 1.0F - kWarpNearMetres / kWarpFarMetres;
// The slot the frame's picture is drawn into (DirectBegin); -1: none (the copies)
[[nodiscard]] int DirectDrawingSlot();
// After DirectRecordEnd: the frame's picture's motion and depth images (a layer an eye, left in TRANSFER_SRC), copied by
// the frame's own commands into the picture's own SpaceWarp images - or, without those, by the headset thread as it
// shows the picture
void NoteMotion(VkCommandBuffer command, VkImage color, VkImage depth);
// A PNG of RGBA pixels (alpha left out)
bool WriteDumpPng(const std::string& path, const uint8_t* rgba, uint32_t width, uint32_t height);
// The picture dumps were just written (DebugDump): the motion pass dumps its own images too
bool TakeMotionDumpAsk();

// The renderer found the device lost: the headset thread ends its session at once.
void NoteDeviceLost();
// Ends the session and the headset thread (before the device is destroyed). A thread held up by a
// runtime that cannot finish on a lost device is left to the process's exit after a few seconds.
void Shutdown();

} // namespace Fast::VrVulkan

#endif
