// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;

layout (push_constant) uniform settings {
    float gamma;
    bool hdr;
    bool srgb_input;
    bool mask;          // gow3 VR: black texels show what is under them
    vec2 uv_offset;     // gow3 VR: the part of the input drawn
    vec2 uv_scale;
    float white;        // gow3 HDR: nits of the SDR white
    float highlights;   // gow3 HDR: the brightest texels times this
} pp;

const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
vec3 gamma(vec3 rgb) {
    return mix(
        a * pow(rgb, vec3(1.0 / (2.4 + 1.0 - pp.gamma))) - b,
        d * rgb / pp.gamma,
        lessThan(rgb, vec3(cutoff))
    );
}

// Exact inverse of gamma() at unit gamma, for buffers that are sRGB encoded but must be sampled
// through a UNORM view because Vulkan has no sRGB variant of the 10-bit format.
vec3 degamma(vec3 rgb) {
    return mix(
        pow(max(rgb + b, 0.0) / a, vec3(2.4)),
        rgb / d,
        lessThan(rgb, vec3(d * cutoff))
    );
}

// gow3 HDR: the game's SDR picture as HDR10. Concrete Genie's own HDR output (UE 4.17's, which it
// never turns on) has other colours than the picture the game was made with, so colours and
// midtones stay the SDR picture's, as a gamma 2.2 display shows it, and only the brightest texels
// go above the SDR white, keeping their hue.
vec3 hdr10(vec3 rgb) {
    vec3 encoded = mix(a * pow(max(rgb, 0.0), vec3(1.0 / 2.4)) - b, d * rgb, lessThan(rgb, vec3(cutoff)));
    vec3 c = pow(clamp(encoded, 0.0, 1.0), vec3(2.2));
    float t = clamp((max(c.r, max(c.g, c.b)) - 0.6) / 0.4, 0.0, 1.0);
    c *= 1.0 + (pp.highlights - 1.0) * t * t * t;
    vec3 wide = vec3(dot(c, vec3(0.6274, 0.3293, 0.0433)), dot(c, vec3(0.0691, 0.9195, 0.0114)),
                     dot(c, vec3(0.0164, 0.0880, 0.8956)));
    vec3 p = pow(max(wide, 0.0) * pp.white / 10000.0, vec3(0.1593017578125));
    return pow((0.8359375 + 18.8515625 * p) / (1.0 + 18.6875 * p), vec3(78.84375));
}

void main() {
    vec4 color_linear = texture(texSampler, pp.uv_offset + uv * pp.uv_scale);
    if (pp.mask && all(lessThan(color_linear.rgb, vec3(0.5 / 255.0)))) discard;
    if (pp.srgb_input) color_linear.rgb = degamma(color_linear.rgb);
    if (pp.hdr) {
        color = vec4(hdr10(color_linear.rgb), 1.0);
    } else {
        color = vec4(gamma(color_linear.rgb), color_linear.a);
    }
}
