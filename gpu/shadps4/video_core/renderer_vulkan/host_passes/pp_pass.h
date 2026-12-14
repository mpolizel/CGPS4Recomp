//  SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
//  SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <span>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {
class Frame;
}

namespace Vulkan::HostPasses {

class PostProcessingPass {
public:
    struct Settings {
        float gamma = 1.0f;
        u32 hdr = 0;
        u32 srgb_input = 0;
        u32 mask = 0;                  ///< gow3 VR: black texels show what is under them
        float uv_offset[2] = {0, 0};   ///< gow3 VR: the part of the input drawn
        float uv_scale[2] = {1, 1};
        float white = 200.0f;          ///< gow3 HDR: nits of the SDR white
        float highlights = 1.0f;       ///< gow3 HDR: the brightest texels times this
    };

    /// gow3 VR: one part of the input drawn into one rectangle of the frame (pixels).
    struct Layer {
        float x, y, width, height;
        float u, v, u_size, v_size;
        bool mask;
    };

    void Create(vk::Device device, vk::Format surface_format);

    void Render(vk::CommandBuffer cmdbuf, vk::ImageView input, vk::Extent2D input_size,
                Frame& output, Settings settings);

    /// gow3 VR: the layers drawn in order over a cleared frame.
    void RenderLayers(vk::CommandBuffer cmdbuf, vk::ImageView input, Frame& output,
                      Settings settings, std::span<const Layer> layers);

private:
    vk::UniquePipeline pipeline{};
    vk::UniquePipelineLayout pipeline_layout{};
    vk::UniqueDescriptorSetLayout desc_set_layout{};
    vk::UniqueSampler sampler{};
};

} // namespace Vulkan::HostPasses
