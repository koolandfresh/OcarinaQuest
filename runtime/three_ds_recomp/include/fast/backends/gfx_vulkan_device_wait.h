#pragma once

// vkDeviceWaitIdle needs every queue of the device to be free of other threads while it runs
// (host access to all of them must be externally synchronized). In VR the headset thread and
// the OpenXR runtime use a queue of their own (gfx_vulkan_openxr.h), so the renderer's waits go
// through this function, which holds the lock that headset thread keeps around its queue work.
// Without a headset session it is vkDeviceWaitIdle. On a lost device it does not wait for a
// runtime that may never let go of the queue.

#include <vulkan/vulkan.h>

namespace Fast::VrVulkan {

VkResult DeviceWaitIdle(VkDevice device);

} // namespace Fast::VrVulkan
