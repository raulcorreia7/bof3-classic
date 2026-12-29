#version 450

layout(location = 0) in ivec2 pos;
layout(location = 1) in ivec2 uv;
layout(location = 2) in uvec2 tc;
layout(location = 3) in vec4 color;
layout(location = 4) in uvec4 twin;
layout(location = 5) in ivec4 bounds;

layout(set = 1, binding = 0) uniform VertexUbo
{
    vec2 drawOffset;
    vec2 targetSize;
};

layout(location = 0) out vec4 vertexColor;
layout(location = 1) out vec2 rawUV;
layout(location = 2) flat out uint tpage;
layout(location = 3) flat out uint clut;
layout(location = 4) flat out uvec4 texWindow;
layout(location = 5) flat out ivec4 uvBounds;

void main()
{
    uint texWord = tc.y;
    bool isPoly = (texWord & 0x2000u) != 0u;
    vec2 shift = isPoly ? vec2(0.5) : vec2(0.0);
    vec2 ndc = ((vec2(pos) + drawOffset + shift) / (targetSize * 0.5)) - 1.0;
    gl_Position = vec4(ndc.x, -ndc.y, 0.0, 1.0);

    vertexColor = color;
    rawUV = isPoly ? vec2(uv) : (vec2(uv) - vec2(0.5));
    tpage = texWord & 0xE1FFu;
    clut = tc.x;
    texWindow = twin;
    uvBounds = bounds;
}
