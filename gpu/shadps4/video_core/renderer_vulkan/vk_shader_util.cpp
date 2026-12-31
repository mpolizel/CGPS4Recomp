// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "common/assert.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

vk::ShaderModule CompileSPV(std::span<const u32> code, vk::Device device) {
    // gow3 GOW3_COLD_SHADERS=<number> (diagnostics): an unused constant with that value in every
    // shader, so that the driver's own disk cache misses, as on a player's first run.
    static const u32 cold = [] {
        const char* env = std::getenv("GOW3_COLD_SHADERS");
        return env ? u32(std::strtoul(env, nullptr, 0)) : 0u;
    }();
    std::vector<u32> changed;
    if (cold && code.size() > 5) {
        // OpModuleProcessed-free and valid anywhere before the types: OpString %new "<number>".
        const std::string text = std::to_string(cold);
        std::vector<u32> op(2 + text.size() / 4 + 1);
        op[0] = u32(op.size() << 16) | 7u;
        op[1] = code[3];
        std::memcpy(&op[2], text.data(), text.size());
        std::size_t at = 5;
        while (at < code.size()) {
            const u32 name = code[at] & 0xffff;
            // Capability, Extension, ExtInstImport, MemoryModel, EntryPoint, ExecutionMode(Id)
            if (name != 17 && name != 10 && name != 11 && name != 14 && name != 15 && name != 16 &&
                name != 331) {
                break;
            }
            at += code[at] >> 16;
        }
        changed.assign(code.begin(), code.end());
        changed[3] += 1;
        changed.insert(changed.begin() + at, op.begin(), op.end());
        code = changed;
    }
    const vk::ShaderModuleCreateInfo shader_info = {
        .codeSize = code.size() * sizeof(u32),
        .pCode = code.data(),
    };

    auto [module_result, module] = device.createShaderModule(shader_info);
    ASSERT_MSG(module_result == vk::Result::eSuccess, "Failed to compile SPIR-V shader: {}",
               vk::to_string(module_result));
    return module;
}

} // namespace Vulkan
