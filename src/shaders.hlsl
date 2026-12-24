// One triangle that covers the viewport; every part of the picture is drawn with it.
struct Corner {
    float4 position : SV_Position;
    float2 uv : TEXCOORD0;
};

Corner vertexMain(uint id : SV_VertexID) {
    Corner c;
    c.uv = float2((id << 1) & 2, id & 2);
    c.position = float4(c.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return c;
}

cbuffer Video : register(b0) {
    float4 red, green, blue; // YCbCr to RGB: factors for Y, Cb, Cr and an offset
    float2 used;             // part of the texture that holds the picture
    float2 lumaTexel;
};
Texture2D<float> luma : register(t0);
Texture2D<float2> chroma : register(t1);
Texture2D<float4> text : register(t2);
SamplerState smooth : register(s0);

float4 videoMain(Corner c) : SV_Target {
    float2 at = c.uv * used;
    float y = luma.Sample(smooth, clamp(at, lumaTexel * 0.5, used - lumaTexel * 0.5));
    // colour samples sit on the left pixel of each pair
    float2 cc = chroma.Sample(smooth, clamp(at + float2(lumaTexel.x * 0.5, 0), lumaTexel, used - lumaTexel));
    float4 v = float4(y, cc, 1);
    return float4(saturate(float3(dot(red, v), dot(green, v), dot(blue, v))), 1);
}

// Chromium's pages come with their colours already multiplied by their opacity
float4 textMain(Corner c) : SV_Target {
    return text.Sample(smooth, c.uv);
}

// Small copies for previews: both planes keep their values. 16 smooth samples cover the area of one new pixel.
float4 area(Corner c, float2 shift) {
    const float2 size = used * float2(ddx(c.uv.x), ddy(c.uv.y));
    return float4(c.uv * used + shift * size, size);
}

float smallLumaMain(Corner c) : SV_Target {
    const float4 a = area(c, 0);
    float sum = 0;
    for (uint i = 0; i < 16; i++) sum += luma.Sample(smooth, clamp(a.xy + a.zw * (float2(i % 4, i / 4) - 1.5) / 4, lumaTexel * 0.5, used - lumaTexel * 0.5));
    return sum / 16;
}

// colour samples sit on the left pixel of each pair, in the source and in the copy
float2 smallChromaMain(Corner c) : SV_Target {
    const float4 a = area(c, float2(-0.25, 0));
    float2 sum = 0;
    for (uint i = 0; i < 16; i++) sum += chroma.Sample(smooth, clamp(a.xy + float2(lumaTexel.x * 0.5, 0) + a.zw * (float2(i % 4, i / 4) - 1.5) / 4, lumaTexel, used - lumaTexel));
    return sum / 16;
}
