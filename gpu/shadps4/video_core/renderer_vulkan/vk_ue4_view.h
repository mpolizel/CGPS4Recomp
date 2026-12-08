// SPDX-License-Identifier: GPL-2.0-or-later
// The UE4 engine version's View uniform buffer layout and the shaders the UE4 hooks (frame map,
// motion vectors, DLSS) look for. GOW3_UE4_ENGINE=4.17 (Concrete Genie, run.py's game profile)
// selects UE 4.17's; anything else UE 4.21's (the earlier UE4 port).
//
// UE 4.17 (Concrete Genie, capture of the title screen at 50% render scale, 2026-12-07): a
// 2800-byte View buffer; ClipToPrevClip, TemporalAAJitter and ViewSizeAndInvSize sit 64 bytes
// before 4.21's (1760 / 1824 / 1888), NearPlane at 2048, the frame number at 2068. No
// PreExposure, MipBias or CameraCut fields where 4.21 has them (0: not read). TAA is two draws
// (fs 39dc75907e2f8f98, its CurrentFrameWeight 0.375 from the ini, and 37b7a489eeef83fa, the
// responsive pixels) at the render size; bloom, the tonemap and the film grain follow at the
// render size and fs ac96dd48f6ff8cac upscales the result into the display buffer (no TAAU in
// 4.17).

#pragma once

#include <cstdlib>
#include <cstring>

#include "common/types.h"

namespace Vulkan::Ue4View {

struct Layout {
    u32 bytes;
    u32 clip_to_prev_clip, jitter, view_size, buffer_size, pre_exposure, near_plane, mip_bias,
        frame_number, frame_index, camera_cut;
    u64 taa_normal, taa_responsive;
    u64 upscale; ///< fs of the render-size-to-display upscale draw (4.17), 0 if none
    bool late_upscale; ///< DLSS upscales at `upscale`; TAA passes the scene colour through
};

inline constexpr Layout Ue421{3296, 1824, 1888, 1952, 1968, 2004, 2112, 2128, 2140, 2144, 2148,
                              0xe88c8fcbe08ea0b6ULL, 0xe5588ed466d8f2f3ULL, 0, false};
inline constexpr Layout Ue417{2800, 1760, 1824, 1888, 1904, 0, 2048, 0, 2068, 2072, 0,
                              0x39dc75907e2f8f98ULL, 0x37b7a489eeef83faULL,
                              0xac96dd48f6ff8cacULL, true};

inline const Layout& Get() {
    static const Layout& layout = []() -> const Layout& {
        const char* engine = std::getenv("GOW3_UE4_ENGINE");
        return engine && std::strcmp(engine, "4.17") == 0 ? Ue417 : Ue421;
    }();
    return layout;
}

inline bool IsTaa(u64 hash) {
    return hash == Get().taa_normal || hash == Get().taa_responsive;
}

} // namespace Vulkan::Ue4View
