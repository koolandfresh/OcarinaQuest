// Included in the standalone Vulkan pipeline translation unit, inside Fast.
// Older point-shadow recipes also describe a combined-sampler eye variant.
// The current eye layout lacks the previous, point and contact shadow maps.
// Build the matching layout for these cache entries only. Never allocate or
// submit a draw descriptor set or change the layout used by a live frame.
struct StandaloneLightingLayout {
    VkDevice device;
    VkPipelineLayout layout = VK_NULL_HANDLE;

    ~StandaloneLightingLayout() {
        if (layout) vkDestroyPipelineLayout(device, layout, nullptr);
    }

    VkPipelineLayout get() {
        if (layout) return layout;
        // The build imports the actual base bindings and push constant range.
        #include "standalone_base_layout.inc"
        std::vector<VkDescriptorSetLayoutBinding> extended(bindings.begin(), bindings.end());
        for (uint32_t slot : {11U, 27U, 29U}) {
            extended.push_back({slot, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1,
                                VK_SHADER_STAGE_FRAGMENT_BIT, nullptr});
        }
        VkDescriptorSetLayoutCreateInfo desc{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        desc.bindingCount = static_cast<uint32_t>(extended.size());
        desc.pBindings = extended.data();
        VkDescriptorSetLayout set = VK_NULL_HANDLE;
        if (vkCreateDescriptorSetLayout(device, &desc, nullptr, &set) != VK_SUCCESS)
            throw std::runtime_error("cannot create standalone lighting descriptor layout");
        VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        info.setLayoutCount = 1;
        info.pSetLayouts = &set;
        info.pushConstantRangeCount = 1;
        info.pPushConstantRanges = &nativeDrawPush;
        VkPipelineLayout made = VK_NULL_HANDLE;
        auto result = vkCreatePipelineLayout(device, &info, nullptr, &made);
        vkDestroyDescriptorSetLayout(device, set, nullptr);
        if (result != VK_SUCCESS)
            throw std::runtime_error("cannot create standalone lighting pipeline layout");
        return layout = made;
    }
};
