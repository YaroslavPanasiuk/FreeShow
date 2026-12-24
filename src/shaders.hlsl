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
cbuffer Layer : register(b1) {
    float opacity;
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
    return float4(saturate(float3(dot(red, v), dot(green, v), dot(blue, v))) * opacity, opacity);
}

// Chromium's pages come with their colours already multiplied by their opacity
float4 textMain(Corner c) : SV_Target {
    return text.Sample(smooth, c.uv);
}

// Small copies for previews. 16 smooth samples cover the area of one new pixel; the result is coded as in JPEG files.
float3 areaRgb(Corner c, float2 shift) {
    const float2 size = used * float2(ddx(c.uv.x), ddy(c.uv.y));
    const float2 at = c.uv * used + shift * size;
    float3 sum = 0;
    for (uint i = 0; i < 16; i++) {
        const float2 p = at + size * (float2(i % 4, i / 4) - 1.5) / 4;
        sum.x += luma.Sample(smooth, clamp(p, lumaTexel * 0.5, used - lumaTexel * 0.5));
        sum.yz += chroma.Sample(smooth, clamp(p + float2(lumaTexel.x * 0.5, 0), lumaTexel, used - lumaTexel));
    }
    const float4 v = float4(sum / 16, 1);
    return saturate(float3(dot(red, v), dot(green, v), dot(blue, v)));
}
static const float3 BRIGHTNESS = float3(0.299, 0.587, 0.114);

float smallLumaMain(Corner c) : SV_Target {
    return dot(areaRgb(c, 0), BRIGHTNESS);
}

float2 smallChromaMain(Corner c) : SV_Target {
    const float3 rgb = areaRgb(c, 0);
    return (rgb.br - dot(rgb, BRIGHTNESS)) / float2(1.772, 1.402) + 128 / 255.0;
}

// A finished picture for NDI: UYVY, two pixels in one, coded as HD video (BT.709, limited range).
Texture2D<float4> finished : register(t3);
cbuffer Finished : register(b0) {
    float2 scale; // pixels of the finished picture for one of the new
};

float3 finishedAt(int2 pixel) {
    float3 colour = 0;
    [branch] if (all(scale == 1)) colour = finished.Load(int3(pixel, 0)).rgb;
    else {
        float2 size;
        finished.GetDimensions(size.x, size.y);
        for (uint i = 0; i < 16; i++) colour += finished.SampleLevel(smooth, (pixel + (float2(i % 4, i / 4) + 0.5) / 4) * scale / size, 0).rgb / 16;
    }
    return colour;
}

float4 packedMain(Corner c) : SV_Target {
    const float3 weight = float3(0.2126, 0.7152, 0.0722);
    const int2 at = int2(c.position.xy) * int2(2, 1);
    const float3 left = finishedAt(at), right = finishedAt(at + int2(1, 0)), both = (left + right) / 2;
    const float2 colour = (both.br - dot(both, weight)) / float2(1.8556, 1.5748) * 224 + 128;
    return float4(colour.x, dot(left, weight) * 219 + 16, colour.y, dot(right, weight) * 219 + 16) / 255;
}
