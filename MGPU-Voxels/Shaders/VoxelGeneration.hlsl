// The immutable 2D biome/climate tile is shared with the CPU maps. All
// density, material, feature and edit decisions below use integer arithmetic.
cbuffer Chunk : register(b0)
{
    int3 origin;
    uint seed;
    int version, bottom, sea, amplitude;
    int noiseStep, tunnelWidth;
    uint plants, hasEdits;
    int3 firstRegion;
};
ByteAddressBuffer input : register(t0);
RWByteAddressBuffer cells : register(u0); // 4096 uint IDs, followed by unedited bytes
RWByteAddressBuffer packed : register(u1); // immutable once the ticket is published

static const uint Air=0, Grass=1, Dirt=2, Stone=3, Wood=6, Leaves=7, Ore=8, Water=9;
static const int Unit=4096;

uint SampleNode(uint domain, int3 p)
{
    uint h = seed ^ domain ^ (asuint(p.x)*0x9e3779b9u) ^
             (asuint(p.y)*0xc2b2ae35u) ^ (asuint(p.z)*0x85ebca6bu);
    h = (h ^ (h>>16))*0x7feb352du;
    h = (h ^ (h>>15))*0x846ca68bu;
    return h ^ (h>>16);
}

// Divide before adding the phase. The shifted coordinate itself can be
// outside int32, even when the node and remainder are representable.
int2 Split(int p, int span, int phase)
{
    int q = p < 0 ? -1 - ((-1-p)/span) : p/span;
    int r = asint(asuint(p)-asuint(q)*uint(span)) + span*phase/13;
    return int2(q + r/span, r%span);
}

int HeightNode(int x, int z)
{
    return int(SampleNode(0,int3(x,0,z)) % uint(2*amplitude+1));
}

int Legacy(int2 p)
{
    int s = noiseStep;
    int2 x = Split(p.x,s,0), z = Split(p.y,s,0);
    int a = HeightNode(x.x,z.x)*(s-x.y) + HeightNode(x.x+1,z.x)*x.y;
    int b = HeightNode(x.x,z.x+1)*(s-x.y) + HeightNode(x.x+1,z.x+1)*x.y;
    return sea-amplitude + (a*(s-z.y)+b*z.y+s*s/2)/(s*s);
}

int2 Axis(int p, int span, int phase)
{
    int2 a = Split(p,span,phase);
    int t = a.y*Unit/span;
    a.y = (t*t/Unit)*(3*Unit-2*t)/Unit;
    return a;
}

int MixQ(int a, int b, int t) { return a+(b-a)*t/Unit; }
int Node(uint domain, int x, int y, int z)
{
    return int(SampleNode(domain,int3(x,y,z))>>19)-Unit;
}

int Plane(uint domain, int2 x, int y, int2 z)
{
    return MixQ(MixQ(Node(domain,x.x,y,z.x),Node(domain,x.x+1,y,z.x),x.y),
                MixQ(Node(domain,x.x,y,z.x+1),Node(domain,x.x+1,y,z.x+1),x.y),z.y);
}

int Field(uint domain, int3 p, int span, int height)
{
    int2 x=Axis(p.x,span,3), y=Axis(p.y,height,5), z=Axis(p.z,span,7);
    return MixQ(Plane(domain,x,y.x,z),Plane(domain,x,y.x+1,z),y.y);
}

bool Rock(int3 p, int baseY, int displacement, int cover)
{
    bool rock=p.y<=bottom;
    if (p.y>bottom && p.y<=sea+amplitude)
    {
        int depth=baseY-p.y;
        int density=depth*Unit;
        if (displacement && abs(depth)<=displacement)
            density+=displacement*Field(0x83274e91u,p,12,5);
        rock=density>=0;
        if (density>=cover*Unit)
        {
            rock=Field(0xf32e36adu,p,19,11)<=1950;
            int width=tunnelWidth*155;
            if (rock && abs(Field(0xb61af52du,p,14,12))<width)
                rock=abs(Field(0x39e705c3u,p,14,12))>=width;
        }
    }
    return rock;
}

uint Plant(int3 local)
{
    uint result=Air;
    [loop] for (uint i=0; i<plants; ++i)
    {
        int4 site=asint(input.Load4(4096+16*i));
        int3 d=local-site.xyz;
        int trunk=site.w&15, extra=(site.w>>5)&1;
        if (d.y<1 || d.y>trunk+2) continue;
        int distance2=d.x*d.x+d.z*d.z;
        if (!distance2 && d.y<=trunk) return Wood;
        int h=d.y-trunk;
        int reach=-1;
        if (!trunk) reach=h==1 ? 1+extra : 0;
        else if (site.w&16)
        {
            if (h>=-4) reach=h==-4 ? 9 : h<=-2 ? 4 : h<=1 ? 1 : 0;
        }
        else if (h>=-1)
        {
            int radius=2+extra-abs(h);
            reach=h==2 ? 1 : radius*radius+1;
        }
        if (distance2<=reach) result=Leaves;
    }
    return result;
}

[numthreads(8,8,1)]
void Generate(uint3 tid : SV_DispatchThreadID)
{
    int3 local=int3(tid.x,0,tid.y);
    int3 p=origin+local;
    int4 column=asint(input.Load4((tid.x*16+tid.y)*16));
    int top=version==1 ? Legacy(p.xz) : column.x;
    int soil=column.z&255;
    uint mask=0xffff;
    if (version>=3 && origin.y<=top && origin.y+15>=bottom)
    {
        // Keep only runs of at least three, with the same two-cell support
        // halo on either side of the chunk as Volume::Mask.
        uint raw=0;
        [loop] for (int i=0; i<20; ++i)
            if (Rock(p+int3(0,i-2,0),column.y,column.w&255,column.w>>8)) raw|=1u<<i;
        uint runs=raw & (raw>>1) & (raw>>2);
        mask=runs | (runs>>1) | (runs>>2);
    }
    [loop] for (int y=0; y<16; ++y)
    {
        int wy=origin.y+y;
        uint id=Air;
        if (wy>top)
        {
            if (version>=5 && wy<=sea) id=Water;
            else if (plants) id=Plant(local+int3(0,y,0));
        }
        else if (wy>=bottom && (mask & (1u<<y)))
        {
            id=wy==top ? (column.z>>8)&255 : top-wy<=soil ? (column.z>>16)&255 : Stone;
        }
        cells.Store(4*((tid.x*16+y)*16+tid.y),id);
    }
}

void Deposit(int3 local)
{
    if (any(local<0) || any(local>=16)) return;
    int y=origin.y+local.y;
    if (y<=bottom || asint(input.Load((local.x*16+local.z)*16))-y<4) return;
    uint old;
    // Intersecting deposits can only replace stone, and always with the same ore.
    cells.InterlockedCompareExchange(4*((local.x*16+local.y)*16+local.z),Stone,Ore,old);
}

// 16 cells plus six on each side intersect at most four 12-cell regions.
[numthreads(4,4,4)]
void Veins(uint3 tid : SV_DispatchThreadID)
{
    int3 region=firstRegion+int3(tid);
    uint bits=SampleNode(0x692ce5b7u,region);
    if ((bits>>30)==0) return;
    int3 start=asint(asuint(region)*12u-asuint(origin))+
               int3(bits%12,(bits>>5)%12,(bits>>10)%12);
    int extent=5-int((bits>>15)%3), axis=int((bits>>17)%3);
    int slope=int((bits>>20)%7)-3, bend=(bits&(1u<<24)) ? 1 : -1;
    [loop] for (int t=-extent; t<=extent; ++t)
    {
        int3 d=int3(t,t*slope/4,bend*abs(t)/3);
        int3 c=start+(axis==0 ? d : axis==1 ? d.yzx : d.zxy);
        Deposit(c);
        Deposit(c+int3(1,0,0)); Deposit(c-int3(1,0,0));
        Deposit(c+int3(0,1,0)); Deposit(c-int3(0,1,0));
        Deposit(c+int3(0,0,1)); Deposit(c-int3(0,0,1));
    }
}

// One writer per DWORD, including adjacent edits and explicit air deletions.
[numthreads(64,1,1)]
void ApplyEdits(uint3 tid : SV_DispatchThreadID)
{
    uint at=tid.x*4;
    uint4 b=cells.Load4(at*4);
    uint original=b.x | (b.y<<8) | (b.z<<16) | (b.w<<24);
    uint value=original;
    if (hasEdits)
    {
        cells.Store(16384+at,original);
        uint edits=input.Load(4608+at);
        [unroll] for (uint shift=0; shift<32; shift+=8)
        {
            uint e=(edits>>shift)&255;
            if (e) value=(value & ~(255u<<shift)) | ((e-1)<<shift);
        }
    }
    packed.Store(at,value);
}
