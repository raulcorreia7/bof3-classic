#version 450

layout(location = 0) in vec2 vUv;

layout(set = 2, binding = 0) uniform sampler2D texSrc;

layout(set = 3, binding = 0) uniform PresentUbo
{
    vec4 srcRect;
    float rgb24Mode;
};

layout(location = 0) out vec4 FragColor;

uint rgb5551ToU16(vec4 c)
{
    uint r = uint(c.r * 31.0 + 0.5);
    uint g = uint(c.g * 31.0 + 0.5);
    uint b = uint(c.b * 31.0 + 0.5);
    uint a = c.a >= 0.5 ? 1u : 0u;
    return r | (g << 5u) | (b << 10u) | (a << 15u);
}

void main()
{
    ivec2 dispOrigin = ivec2(srcRect.xy);
    ivec2 maxRel = max(ivec2(srcRect.zw) - ivec2(1), ivec2(0));
    ivec2 rel = clamp(ivec2(floor(vUv * srcRect.zw)), ivec2(0), maxRel);

    if (rgb24Mode > 0.5)
    {
        int byteBase = rel.x * 3;
        int wordOff = byteBase >> 1;
        int vramY = (dispOrigin.y + rel.y) & 511;
        uint w0 = rgb5551ToU16(texelFetch(texSrc, ivec2((dispOrigin.x + wordOff) & 1023, vramY), 0));
        uint w1 = rgb5551ToU16(
            texelFetch(texSrc, ivec2((dispOrigin.x + wordOff + 1) & 1023, vramY), 0));
        uint packed = (w0 | (w1 << 16u)) >> (uint(byteBase & 1) * 8u);
        vec3 color = vec3(float(packed & 0xFFu), float((packed >> 8u) & 0xFFu),
                          float((packed >> 16u) & 0xFFu)) /
                     255.0;
        FragColor = vec4(color, 1.0);
        return;
    }

    ivec2 coord = (dispOrigin + rel) & ivec2(1023, 511);
    vec3 color = texelFetch(texSrc, coord, 0).rgb;
    FragColor = vec4(color, 1.0);
}
