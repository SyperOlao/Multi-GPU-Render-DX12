// Retain the cloud detail of the scene's cubemap in wet weather.
float3 WeatherSky(float3 sky)
{
    float luminance = dot(sky,float3(.2126,.7152,.0722));
    float3 clouds = float3(.51,.62,.75)*(.20+.58*luminance);
    return lerp(clouds,sky,worldBuffer.AmbientLight.a);
}
