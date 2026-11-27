// SPDX-FileCopyrightText: Copyright 2026 GRRport
// SPDX-License-Identifier: GPL-2.0-or-later

// The frame's 2D draws (Scene::ScreenDraw) and their data in words, at set 1.

struct Draw {
    uint programs;
    uint vertices;
    uint stride;
    uint attributes;
    uint indices;
    uint vertex_constants;
    uint pixel_constants;
    uint texture;
    uint sampler_bits;
    uint texture2;
    uint skin;
    uint bones;
};

layout(set = 1, binding = 0, std430) readonly buffer Draws {
    Draw draws[];
};
layout(set = 1, binding = 1, std430) readonly buffer Data {
    uint words[];
};

// Scene::ScreenVertex*, Scene::ScreenPixel* and the draw's other flags.
const uint VertexScreen = 0u;
const uint Vertex2DColor = 1u;
const uint Vertex3DMap1Color = 2u;
const uint Vertex3D = 3u;
const uint VertexMovie = 4u;
const uint VertexSkin = 5u;
const uint PixelColour = 0u;
const uint PixelTexture = 1u;
const uint PixelTextureGamma = 2u;
const uint PixelComicColour = 3u;
const uint PixelMap1 = 4u;
const uint PixelRamp = 5u;
const uint PixelText = 6u;
const uint PixelMovie = 8u;
const uint PixelColmat = 0x10u;
const uint PixelMasked = 0x20u;
const uint PixelScissor = 0x40u;
const uint DrawStrip = 1u << 16;
const uint DrawIndexed = 1u << 17;
const uint DrawIndex32 = 1u << 18;
const uint SamplerClamp = 1u;
const uint SamplerPoint = 2u;
const uint TextureMovie = 0xffffffffu;
const uint TextureHeld = 0xfffffffeu;

// Constant i of the block at word first.
float Constant(uint first, uint i) {
    return uintBitsToFloat(words[first + i]);
}

vec4 Constant4(uint first, uint i) {
    return vec4(Constant(first, i), Constant(first, i + 1u), Constant(first, i + 2u),
                Constant(first, i + 3u));
}
