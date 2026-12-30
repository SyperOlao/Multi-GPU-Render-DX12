// See Voxels::EffectData. WaterQuad.word bit 31 selects the second stream.
struct EffectData {
    float width;
    float3 along; float height;
    float kind, alpha, phase, variation;
};
StructuredBuffer<EffectData> effects : register(t1, space3);

WaterVertex EffectVertex(WaterQuad surface, uint vertex)
{
    EffectData fx = effects[surface.word & 0x7fffffffu];
    static const float2 corners[] = {
        float2(-1,-1),float2(-1,1),float2(1,1),
        float2(-1,-1),float2(1,1),float2(1,-1)
    };
    float2 uv = corners[vertex];
    float3 right = worldBuffer.InvView[0].xyz;
    float3 up = worldBuffer.InvView[1].xyz;
    float3 u = right * fx.width, v = up * fx.height;
    float3 toEye = worldBuffer.EyePosW-surface.origin;
    uint kind = (uint)fx.kind;
    if (kind == 0) {
        // Anchor the streak at the leading end so it never enters the roof.
        float3 axis = normalize(fx.along);
        float distance = max(length(toEye),.001);
        float3 side = cross(axis,toEye/distance);
        // Keep a fine line at distance and avoid wide ribbons near the eye.
        float pixel = 2*distance*worldBuffer.InvRenderTargetSize.y/worldBuffer.Proj[1][1];
        float width = clamp(fx.width,.8*pixel,.0026*distance);
        u = side * rsqrt(max(dot(side,side),1e-6)) * width;
        v = axis * fx.height;
        surface.origin -= v;
    } else if (kind==3 || kind==4) {
        u = float3(fx.width,0,0);
        v = float3(0,0,fx.height);
    } else {
        float s,c;
        sincos(fx.phase,s,c);
        if (kind==5) {
            // A melting crystal rests on the surface.
            right = float3(1,0,0);
            up = float3(0,0,1);
        }
        u = (right*c+up*s)*fx.width;
        v = (up*c-right*s)*fx.height;
        if (kind==1) v *= .86+.14*cos(fx.phase*2.7+fx.variation*9);
    }

    WaterVertex o = (WaterVertex)0;
    o.world = surface.origin + uv.x*u + uv.y*v;
    o.position = mul(float4(o.world,1),worldBuffer.ViewProj);
    o.uv = float3(uv,0);
    float fade = (kind==0 || kind==1) ? smoothstep(.5,2.0,length(toEye)) : 1;
    o.effect = float4(fx.kind+1,fx.alpha*fade,fx.phase,fx.variation);
    return o;
}

// Fold into one half of a 60-degree sector. The stem and two short
// branches then describe all six arms, with no texture or angle lookup.
float Crystal(float2 q, float seed)
{
    float pixel = max(length(ddx(q)),length(ddy(q)));
    float2 a = abs(q);
    const float2 branch = float2(.5,.8660254);
    if (a.y > a.x*.5773503)
        a = float2(dot(a,branch),abs(dot(a,float2(-branch.y,branch.x))));
    float2 outer = a-float2(.54+.1*seed,0);
    float2 inner = a-float2(.31,0);
    float arms = min(length(outer-branch*clamp(dot(outer,branch),0,.31-.1*seed)),
                     length(inner-branch*clamp(dot(inner,branch),0,.13+.07*seed)));
    float stem = length(a-float2(min(a.x,.89),0));
    float edge = min(min(stem-.056,arms-.041),a.x-.14);
    float aa = max(.012,.55*pixel);
    float crystal = 1-smoothstep(-aa,aa,edge);
    // At a few pixels across the fine branches would flicker as they turn.
    float soft = 1-smoothstep(.12,.85,length(q));
    return lerp(crystal,soft,smoothstep(.08,.27,pixel));
}

float4 EffectColor(WaterVertex p)
{
    uint kind = (uint)p.effect.x-1;
    float2 q = p.uv.xy;
    float opacity = p.effect.y;
    float r = length(q);
    float t = p.effect.z;
    float seed = p.effect.w;
    float3 ice = float3(.82,.93,1);
    float4 color = 0;
    if (kind==0) {
        float y = .5+.5*q.y;
        float head = smoothstep(.72,.96,y);
        float core = 1-smoothstep(0,.54+.46*y,abs(q.x));
        float trail = smoothstep(0,.78,y)*(1-smoothstep(.94,1,y));
        float3 tint = lerp(float3(.41,.66,.9),ice,head);
        color = float4(tint,opacity*core*trail*(.48+.18*seed+.24*head));
    } else if (kind==1 || kind==5) {
        float3 frost = lerp(float3(.76,.89,1),1,.25+.75*seed);
        color = float4(frost,opacity*Crystal(q,seed));
    } else if (kind==2) {
        float glint = saturate(1-length(q+float2(.26,.26)));
        color = float4(lerp(float3(.29,.72,.95),1,glint),opacity*(1-smoothstep(.32,.94,r)));
    } else if (kind==3) {
        float aa = max(.04,.5*fwidth(r));
        float ripple = (1-smoothstep(0,aa+.045,abs(r-.84)))*saturate(.08/aa);
        color = float4(ice,.72*opacity*ripple);
    } else if (kind==4) {
        float cells = sin(17*q.x+t)*sin(23*q.y-t)+.55*sin(31*q.x-16*q.y+t);
        float edge = smoothstep(.32,.98,r+cells*.11);
        color = float4(.78,.97,1,.46*opacity*(1-edge)*smoothstep(-.8,.65,cells));
    }
    return color;
}
