// See Voxels::EffectData. WaterQuad.word bit 31 selects the second stream.
struct EffectData {
    float3 across; float width;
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
        float3 side = cross(axis,toEye);
        u = side * rsqrt(max(dot(side,side),1e-6)) * fx.width;
        v = axis * fx.height;
        surface.origin -= v;
    } else if (kind==3 || kind==4) {
        u = float3(fx.width,0,0);
        v = float3(0,0,fx.height);
    } else if (kind==5) {
        u = fx.across;
        v = fx.along;
    } else {
        float s,c;
        sincos(fx.phase,s,c);
        u = (right*c+up*s)*fx.width;
        v = (up*c-right*s)*fx.height;
    }

    WaterVertex o = (WaterVertex)0;
    o.world = surface.origin + uv.x*u + uv.y*v;
    o.position = mul(float4(o.world,1),worldBuffer.ViewProj);
    o.uv = float3(uv,fx.width+uv.y*fx.height);
    if (kind==5) {
        float strip = floor(fx.variation);
        o.uv.x = strip==1 ? uv.x*.5 : (strip-1)*.75 + uv.x*.25;
        fx.variation = frac(fx.variation);
    }
    float fade = (kind==0 || kind==1) ? smoothstep(.5,2.0,length(toEye)) : 1;
    o.effect = float4(fx.kind+1,fx.alpha*fade,fx.phase,fx.variation);
    return o;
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
        float core = saturate(1-abs(q.x));
        color = float4(.58,.8,1,.54*opacity*core*saturate(1-q.y*q.y));
    } else if (kind==1 || kind==6) {
        // Six soft arms with a solid core remain legible as the flakes turn.
        float2 a = abs(q);
        float arm = min(a.y,abs(.866025*a.x-.5*a.y));
        float mask = max(1-smoothstep(.03,.16,arm),1-smoothstep(.2,.48,r));
        mask *= 1-smoothstep(.58,.97,r);
        color = float4(ice,opacity*mask);
    } else if (kind==2) {
        float glint = saturate(1-length(q+float2(.26,.26)));
        color = float4(lerp(float3(.29,.72,.95),1,glint),opacity*(1-smoothstep(.32,.94,r)));
    } else if (kind==3) {
        float ripple = 1-smoothstep(.015,.09,abs(r-.84));
        color = float4(ice,.65*opacity*ripple);
    } else if (kind==4) {
        float cells = sin(17*q.x+t)*sin(23*q.y-t)+.55*sin(31*q.x-16*q.y+t);
        float edge = smoothstep(.32,.98,r+cells*.11);
        color = float4(.78,.97,1,.46*opacity*(1-edge)*smoothstep(-.8,.65,cells));
    } else {
        // For streams effect.y is total length and uv.z is distance from the lip.
        float travel = p.uv.z - t*4.5;
        float x = q.x+seed*3+.025*sin(travel*4+q.x*5);
        float2 coord = float2(x*.85,travel*.28);
        float3 texel = blockTextures.SampleLevel(gsamLinearWrap,float3(coord,WATER_TILE),0).rgb;
        float flow = .4*sin(11*x+travel*2.3)+.29*sin(26*x-travel*3.1)
                   + .2*sin(39*x+travel*5)+.11*sin(74*x-travel*8);
        float spray = 1-smoothstep(0,.95,min(p.uv.z,opacity-p.uv.z)+flow*.42);
        float white = saturate(.19+.28*flow+.46*smoothstep(.33,.9,flow)+.64*spray);
        float3 tint = float3(.035,.36,.53)+texel*.42;
        float edge = 1-smoothstep(.83,1,abs(q.x)+flow*.13);
        color = float4(lerp(tint,ice,white),edge*(.67+.26*white));
    }
    return color;
}
