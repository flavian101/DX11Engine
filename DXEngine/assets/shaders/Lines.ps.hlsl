// Lines.ps.hlsl: LinesPass, over the finished picture: a display colour as it is.
float4 main(float4 position : SV_POSITION, float4 colour : COLOR0) : SV_Target
{
    return colour;
}
