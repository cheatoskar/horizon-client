// One pass of the menu's background blur (ui_blur.cpp): a 9-tap Gaussian along one direction, done with five
// bilinear reads (each read between two texels weighs both). Run twice per direction (horizontal, vertical).
// Built into blur_ps.h (ps_2_0 bytecode, no compiler at run time) with the Windows SDK's fxc:
//   fxc /nologo /T ps_2_0 /E main /O3 /Vn kBlurPs /Fh src\host\ui\blur_ps.h src\host\ui\blur.hlsl
sampler2D src : register(s0);
float4 step : register(c0); // xy: one texel along the blur direction (in uv)

float4 main(float2 uv : TEXCOORD0) : COLOR0 {
    float3 c = tex2D(src, uv).rgb * 0.2270270270;
    c += (tex2D(src, uv + step.xy * 1.3846153846).rgb + tex2D(src, uv - step.xy * 1.3846153846).rgb) * 0.3162162162;
    c += (tex2D(src, uv + step.xy * 3.2307692308).rgb + tex2D(src, uv - step.xy * 3.2307692308).rgb) * 0.0702702703;
    return float4(c, 1.0);
}
