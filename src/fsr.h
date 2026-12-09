// AMD FidelityFX Super Resolution 1 (FSR 1) as two raylib fragment shaders (GLSL 330), used
// only by the GUI to draw player pictures. Ported from the FidelityFX FSR 1 algorithm:
//
//   Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
//   Permission is hereby granted, free of charge, to any person obtaining a copy of this software
//   and associated documentation files (the "Software"), to deal in the Software without
//   restriction, including without limitation the rights to use, copy, modify, merge, publish,
//   distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions: The above copyright
//   notice and this permission notice shall be included in all copies or substantial portions of
//   the Software. THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND.
//
// EASU (edge adaptive spatial upsampling) draws a source rectangle of a texture into a larger
// target: each output pixel reads the 12 source texels around it, finds the local edge direction
// and length from their luma, and filters with a Lanczos-like kernel stretched along the edge,
// clamped to the 2x2 neighbourhood so it never rings. RCAS (robust contrast adaptive sharpening)
// then sharpens at 1:1 with a 5-tap cross whose negative lobe is limited so it never clips.
//
// Both run with raylib's default vertex shader: fragTexCoord is the texture coordinate of the
// output pixel's centre. Only the preview is drawn this way; media and exports never change.
#pragma once

// > EASU
// Uniform: in_size = texture size in texels.
static const char *FSR_EASU_FS =
    "#version 330\n"
    "in vec2 fragTexCoord;\n"
    "in vec4 fragColor;\n"
    "uniform sampler2D texture0;\n"
    "uniform vec2 in_size;\n"
    "out vec4 finalColor;\n"
    "\n"
    "vec3 Tap(vec2 texel) { return texture(texture0, (texel + 0.5) / in_size).rgb; }\n"
    "float Luma(vec3 c) { return c.g + 0.5 * (c.r + c.b); }\n"
    "\n"
    // Direction and length from one bilinear corner C with its cross A (north) B (west) D (east)
    // E (south), weighted by the corner's bilinear weight w.
    "void SetF(inout vec2 dir, inout float len, float w, float lA, float lB, float lC, float lD, float lE)\n"
    "{\n"
    "    float dc = lD - lC, cb = lC - lB;\n"
    "    float len_x = max(abs(dc), abs(cb));\n"
    "    float dir_x = lD - lB;\n"
    "    dir.x += dir_x * w;\n"
    "    len_x = len_x > 0.0 ? clamp(abs(dir_x) / len_x, 0.0, 1.0) : 0.0;\n"
    "    len += len_x * len_x * w;\n"
    "    float ec = lE - lC, ca = lC - lA;\n"
    "    float len_y = max(abs(ec), abs(ca));\n"
    "    float dir_y = lE - lA;\n"
    "    dir.y += dir_y * w;\n"
    "    len_y = len_y > 0.0 ? clamp(abs(dir_y) / len_y, 0.0, 1.0) : 0.0;\n"
    "    len += len_y * len_y * w;\n"
    "}\n"
    "\n"
    // One tap of the kernel: off = texel offset from the output position, rotated to the edge.
    "void TapF(inout vec3 acc_c, inout float acc_w, vec2 off, vec2 dir, vec2 len2, float lob, float clp, vec3 c)\n"
    "{\n"
    "    vec2 v = vec2(dot(off, dir), dot(off, vec2(-dir.y, dir.x))) * len2;\n"
    "    float d2 = min(dot(v, v), clp);\n"
    "    float wb = 0.4 * d2 - 1.0;\n"
    "    float wa = lob * d2 - 1.0;\n"
    "    wb *= wb;\n"
    "    wa *= wa;\n"
    "    wb = 1.5625 * wb - 0.5625;\n"
    "    float w = wb * wa;\n"
    "    acc_c += c * w;\n"
    "    acc_w += w;\n"
    "}\n"
    "\n"
    "void main()\n"
    "{\n"
    "    vec2 pp = fragTexCoord * in_size - 0.5;\n"
    "    vec2 fp = floor(pp);\n"
    "    pp -= fp;\n"
    //     12 taps:    b c
    //               e f g h
    //               i j k l
    //                 n o
    "    vec3 b = Tap(fp + vec2( 0, -1)); vec3 c = Tap(fp + vec2( 1, -1));\n"
    "    vec3 e = Tap(fp + vec2(-1,  0)); vec3 f = Tap(fp + vec2( 0,  0));\n"
    "    vec3 g = Tap(fp + vec2( 1,  0)); vec3 h = Tap(fp + vec2( 2,  0));\n"
    "    vec3 i = Tap(fp + vec2(-1,  1)); vec3 j = Tap(fp + vec2( 0,  1));\n"
    "    vec3 k = Tap(fp + vec2( 1,  1)); vec3 l = Tap(fp + vec2( 2,  1));\n"
    "    vec3 n = Tap(fp + vec2( 0,  2)); vec3 o = Tap(fp + vec2( 1,  2));\n"
    "    float bl = Luma(b), cl = Luma(c), el = Luma(e), fl = Luma(f), gl = Luma(g), hl = Luma(h);\n"
    "    float il = Luma(i), jl = Luma(j), kl = Luma(k), ll = Luma(l), nl = Luma(n), ol = Luma(o);\n"
    "\n"
    "    vec2 dir = vec2(0.0);\n"
    "    float len = 0.0;\n"
    "    SetF(dir, len, (1.0 - pp.x) * (1.0 - pp.y), bl, el, fl, gl, jl);\n"
    "    SetF(dir, len, pp.x * (1.0 - pp.y),         cl, fl, gl, hl, kl);\n"
    "    SetF(dir, len, (1.0 - pp.x) * pp.y,         fl, il, jl, kl, nl);\n"
    "    SetF(dir, len, pp.x * pp.y,                 gl, jl, kl, ll, ol);\n"
    "\n"
    "    float dir_r = dot(dir, dir);\n"
    "    bool zero = dir_r < (1.0 / 32768.0);\n"
    "    dir_r = zero ? 1.0 : inversesqrt(dir_r);\n"
    "    dir.x = zero ? 1.0 : dir.x;\n"
    "    dir *= dir_r;\n"
    "    len = len * 0.5;\n"
    "    len *= len;\n"
    "    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));\n"
    "    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);\n"
    "    float lob = 0.5 - 0.29 * len;\n"
    "    float clp = 1.0 / lob;\n"
    "\n"
    "    vec3 acc_c = vec3(0.0);\n"
    "    float acc_w = 0.0;\n"
    "    TapF(acc_c, acc_w, vec2( 0.0, -1.0) - pp, dir, len2, lob, clp, b);\n"
    "    TapF(acc_c, acc_w, vec2( 1.0, -1.0) - pp, dir, len2, lob, clp, c);\n"
    "    TapF(acc_c, acc_w, vec2(-1.0,  1.0) - pp, dir, len2, lob, clp, i);\n"
    "    TapF(acc_c, acc_w, vec2( 0.0,  1.0) - pp, dir, len2, lob, clp, j);\n"
    "    TapF(acc_c, acc_w, vec2( 0.0,  0.0) - pp, dir, len2, lob, clp, f);\n"
    "    TapF(acc_c, acc_w, vec2(-1.0,  0.0) - pp, dir, len2, lob, clp, e);\n"
    "    TapF(acc_c, acc_w, vec2( 1.0,  1.0) - pp, dir, len2, lob, clp, k);\n"
    "    TapF(acc_c, acc_w, vec2( 2.0,  1.0) - pp, dir, len2, lob, clp, l);\n"
    "    TapF(acc_c, acc_w, vec2( 2.0,  0.0) - pp, dir, len2, lob, clp, h);\n"
    "    TapF(acc_c, acc_w, vec2( 1.0,  0.0) - pp, dir, len2, lob, clp, g);\n"
    "    TapF(acc_c, acc_w, vec2( 1.0,  2.0) - pp, dir, len2, lob, clp, o);\n"
    "    TapF(acc_c, acc_w, vec2( 0.0,  2.0) - pp, dir, len2, lob, clp, n);\n"
    "\n"
    // Deringing: clamp to the 2x2 around the position.
    "    vec3 min4 = min(min(f, g), min(j, k));\n"
    "    vec3 max4 = max(max(f, g), max(j, k));\n"
    "    vec3 color = acc_w != 0.0 ? acc_c / acc_w : f;\n"
    "    finalColor = vec4(clamp(color, min4, max4), 1.0) * fragColor;\n"
    "}\n";
// < EASU

// > RCAS
// Uniforms: texel = 1 / texture size; sharpness = exp2(-stops), 1.0 is the strongest.
static const char *FSR_RCAS_FS =
    "#version 330\n"
    "in vec2 fragTexCoord;\n"
    "in vec4 fragColor;\n"
    "uniform sampler2D texture0;\n"
    "uniform vec2 texel;\n"
    "uniform float sharpness;\n"
    "out vec4 finalColor;\n"
    "\n"
    "void main()\n"
    "{\n"
    //     Cross:    b
    //             d e f
    //               h
    "    vec3 b = texture(texture0, fragTexCoord + vec2( 0.0, -texel.y)).rgb;\n"
    "    vec3 d = texture(texture0, fragTexCoord + vec2(-texel.x,  0.0)).rgb;\n"
    "    vec3 e = texture(texture0, fragTexCoord).rgb;\n"
    "    vec3 f = texture(texture0, fragTexCoord + vec2( texel.x,  0.0)).rgb;\n"
    "    vec3 h = texture(texture0, fragTexCoord + vec2( 0.0,  texel.y)).rgb;\n"
    "    vec3 mn4 = min(min(b, d), min(f, h));\n"
    "    vec3 mx4 = max(max(b, d), max(f, h));\n"
    // The strongest negative lobe that keeps the result within 0..1 for every channel.
    "    vec3 hit_min = min(mn4, e) / max(4.0 * mx4, vec3(1.0 / 65536.0));\n"
    "    vec3 hit_max = (1.0 - max(mx4, e)) / min(4.0 * mn4 - 4.0, vec3(-1.0 / 65536.0));\n"
    "    vec3 lobe_rgb = max(-hit_min, hit_max);\n"
    "    float lobe = max(-(0.25 - 1.0 / 16.0), min(max(lobe_rgb.r, max(lobe_rgb.g, lobe_rgb.b)), 0.0)) * sharpness;\n"
    "    vec3 color = (lobe * (b + d + f + h) + e) / (4.0 * lobe + 1.0);\n"
    "    finalColor = vec4(clamp(color, 0.0, 1.0), 1.0) * fragColor;\n"
    "}\n";
// < RCAS
