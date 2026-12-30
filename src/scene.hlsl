cbuffer Frame : register(b0) {
    row_major float4x4 vp;
    float4 eye;         // w = inspection backdrop
    float4 forward;     // w = aspect
    float4 options;     // tint, map span, viewport width, height
    float4 lod;         // quality, geometric relief, sample count, flags (1 pattern, 2 seams)
    float4 brush; // centre, radius (zero outside sphere mode)
    float4 selectedEye; // frozen face selection, independent of observer
    float4 ranges;    // stud distance, frustum culling, active tree density, menu
    float4 atlas; // toroidal offset, view distance and seconds
};
Texture2D<int2> vaultMap : register(t12);
Texture2D<uint2> vaultTint : register(t13);
Texture2D<float4> wallLut : register(t14);
Texture2D<uint> occupied : register(t8);
int2 address(int2 cell,int level) {
    int2 loc=cell+(int2(atlas.xy)>>level);
    int n=int(options.y)>>level;
    return loc-(loc>=n?n:0)+(loc<0?n:0);
}
Texture2D<float> heights : register(t0);
// Only L0 has metadata. All filtered heights use the original 10.6 format.
uint columnAt(int2 texel) {
    return uint(round(heights.Load(int3(texel,0))*65535.));
}
bool exposedStud(int2 texel) {
    uint threshold=occupied.Load(int3(texel,0));
    return threshold!=255 && (threshold==0 || float(threshold)>ranges.z);
}
Texture2D<float4> paint : register(t1);
Texture2D<float4> hud : register(t2);
Texture2D<float4> pattern : register(t3);
SamplerState linearClamp : register(s0);
SamplerState repeatCell : register(s1);
static const float3 sun = normalize(float3(-1,1.15,1));
static const float3 horizon = float3(.865,.925,.97);

float3 skyColor(float3 dir);
float3 air(float3 c,float d,float3 ray) {
    float t=saturate(d/min(atlas.z,960.));
    float transmittance=exp2(-t*(.82+2.25*t))*(1-smoothstep(.70,.97,t));
    float3 haze=lerp(float3(.65,.813,.963),horizon,smoothstep(.18,.79,t));
    [branch] if(t>.54) {
        float3 sky=skyColor(ray);
        haze=lerp(haze,sky,smoothstep(.54,.955,t));
        // Both meshes converge to the same blue-grey in the overlap.
        // Preserve the original fog curve when the distant layer is off.
        [branch] if(atlas.z>960) {
            float visibility=smoothstep(960,1350,atlas.z)*(1-smoothstep(.25,.97,d/atlas.z));
            float3 ridge=lerp(float3(.32,.51,.65),c,.18);
            haze=lerp(haze,ridge,.38*visibility*smoothstep(.54,.91,t));
        }
    }
    return lerp(haze,c,transmittance);
}
struct HorizonOut {
    float4 pos:SV_POSITION;
    float3 world:TEXCOORD0;
    float3 color:COLOR;
    float2 clipRange:SV_ClipDistance;
};
HorizonOut HorizonVS(float elevation:POSITION,float4 pigment:COLOR,uint id:SV_VertexID) {
    HorizonOut o;
    float2 xz=(float2(id%213,id/213)-106)*32+1;
    float radius=distance(xz,eye.xz);
    // Sink the inner edge under the last local terraces. Never sample the
    // wrapping local height/paint textures outside their populated area.
    float skirt=1-smoothstep(720,917,radius);
    o.world=float3(xz.x,elevation-240*skirt*skirt,xz.y);
    o.pos=mul(float4(o.world,1),vp);
    o.color=pigment.rgb;
    o.clipRange=float2(radius-720,atlas.z-radius);
    return o;
}
float4 HorizonPS(HorizonOut i):SV_TARGET {
    float3 delta=i.world-eye.xyz;
    float d=length(delta);
    float3 c=options.x?float3(.56,.24,.89):i.color;
    return float4(air(c,d,delta/d),1);
}
struct BrickIn {
    float3 pos:POSITION;
    float3 normal:NORMAL;
    float stud:TEXCOORD;
    float3 origin:ORIGIN;
    float4 color:COLOR;
    float4 size:SIZE;
};
struct BrickOut {
    noperspective centroid float4 pos:SV_POSITION;
    float3 world:TEXCOORD0;
    float3 normal:TEXCOORD1;
    float3 local:TEXCOORD2;
    nointerpolation float4 size:TEXCOORD3;
    nointerpolation float4 color:COLOR;
    nointerpolation float kind:TEXCOORD4;
};

float noiseMask(float2 pixel) {
    // Frame invariant. Complementary tests choose exactly one representation.
    return frac(52.982*.999*frac(dot(floor(pixel),float2(.06711056,.00583715))));
}
uint coverMask(float coverage,float2 coord) {
    // At 4x MSAA only the fractional quarter is dithered. Opaque samples
    // of both meshes never compete for the same depth slot.
    uint n=(uint)floor(saturate(coverage)*lod.z+noiseMask(coord));
    return (1u<<n)-1;
}
BrickOut BrickVS(BrickIn b) {
    BrickOut o;
    float3 n=b.normal,p=b.pos;
    float proxy=0;
    int profile=(b.stud==0 || b.stud==4)?max(0,int(-b.size.z)):0;
    if(profile) b.size.z=profile>=13?.8:(profile==9 || profile==10 || profile==12)?.4:1.2;
    if(b.stud==0 && b.size.y>=32) {
        proxy=floor(b.size.y/32);
        b.size.y-=proxy*32;
    }
    if(b.stud==2) {
        // Conservative view-facing rectangle containing the entire cylinder,
        // including the projected side at the horizon.
        float h=.2*b.size.y;
        float3 center=float3(0,h*.5,0);
        float3 v=eye.xyz-b.origin-center;
        float d=length(v);
        v/=d;
        float3 right=abs(v.y)>.99999?float3(1,0,0):normalize(cross(v,float3(0,1,0)));
        float3 up=cross(right,v);
        float extent=.3*abs(v.y)+h*.5*length(v.xz);
        float pad=lod.z>1?.68*d*1.1547/options.w:0;
        p=center+(right*((.3+pad)*p.x)+up*((extent+pad)*p.y))*(d/(d-.34));
    } else if(b.stud==1) {
        p.y*=b.size.y;
    } else if(b.stud==4) {
        if(p.y<-.5) p.y+=1-b.size.z;
    } else {
        float3 halfSize=.5*b.size.xzy;
        p=b.pos*halfSize-float3(0,halfSize.y,0);
        if((profile>0 && profile<=8) || profile>=13) {
            uint turn=(profile-1)&3;
            float2 dir=turn==0?float2(1,0):turn==1?float2(0,1):turn==2?float2(-1,0):float2(0,-1);
            float signY=profile>4 && profile<=8?-1:1;
            float drop=profile>=17?.5:profile>=13?.6:.9;
            if(b.pos.y*signY>0) p.y-=signY*.5*drop*(1+dot(dir,b.pos.xz));
            if(n.y*signY>0) {
                float slope=drop/dot(abs(dir),b.size.xy);
                n=normalize(float3(slope*dir.x,signY,slope*dir.y));
            }
        }
    }
    o.local=p;o.world=p+b.origin;o.normal=n;
    if(b.stud==0 && proxy==0) o.world.y=round(o.world.y*10)*.1;
    o.pos=mul(float4(o.world,1),vp);
    if(b.stud==2) {
        float4 front=mul(float4(b.origin-forward.xyz*.45,1),vp);
        o.pos.z=o.pos.w*(front.w<=.075?1:saturate(front.z/front.w));
    }
    o.color=b.color;o.size=b.size;o.kind=profile==12?5:(profile==9 || profile>=13 || (profile>=1 && profile<=4))?3:b.stud-proxy;
    return o;
}

float3 turnBy(float4 q, float3 p) {
    return p+2*cross(q.xyz,cross(q.xyz,p)+q.w*p);
}
BrickOut MovingVS(BrickIn b,float4 q:ROTATION,out nointerpolation float4 spin:TEXCOORD5) {
    BrickOut o=BrickVS(b);
    spin=q;
    o.world=b.origin+turnBy(q,o.local);
    o.normal=turnBy(q,o.normal);
    o.pos=mul(float4(o.world,1),vp);
    return o;
}

BrickOut boxFace(BrickIn b,uint id,uint face) {
    // Same corner order and diagonal as makeParts(). The first three
    // quads in the box index buffer address the compacted faces.
    float s=(face&1)?1:-1;
    float u=((id+1)&2)?1:-1, v=(id&2)?1:-1;
    float3 pos=(face&1)?float3(s,u,v):float3(s,v,u);
    float3 n=float3(s,0,0);
    b.pos=face<2?pos:face<4?pos.zxy:pos.yzx;
    b.normal=face<2?n:face<4?n.zxy:n.yzx;
    b.stud=0;
    return BrickVS(b);
}

BrickOut FaceVS(BrickIn b,uint id:SV_VertexID) {
    uint packed=uint(b.size.x);
    uint face=(packed>>(5+3*(id>>2)))&7;
    b.size.x=float(packed&31);
    return boxFace(b,id,face);
}

// Only the three potentially front-facing quads need vertex processing.
// Slot 2 has zero stride: changing distance uploads no new geometry.
BrickOut VolumeVS(BrickIn b,uint id:SV_VertexID,float2 volumeParams:VOLUME) {
    uint axis=id>>2;
    float3 delta=selectedEye.xyz-b.origin+float3(0,b.size.z*.5,0);
    uint face=axis*2+(delta[axis]>0 ? 1u : 0u);
    BrickOut o=boxFace(b,id,face);
    o.size.w=volumeParams.x;
    o.kind=volumeParams.y>1 ? -16*volumeParams.y : 0;
    return o;
}

// Four exposed quads per instance. The immutable box holds pigment and UV bounds.
StructuredBuffer<uint4> boxAtlas : register(t11);
BrickOut PacketVS(uint id:SV_VertexID, uint4 batch:BLOCKDATA) {
    uint code=batch[id>>2];
    if(code==0) {
        BrickOut empty=(BrickOut)0;
        empty.pos=float4(0,0,-1,1);
        return empty;
    }
    uint4 src=boxAtlas[code&131071u];
    BrickIn b=(BrickIn)0;
    b.origin=float3(asint(src.x<<16)>>16,asint(src.y),asint(src.x)>>16)*float3(.125,.1,.125);
    b.color=float4((src.z>>uint4(0,8,16,24))&255u)*(1.0/255.0);
    b.size=float4((src.w&255)*.25,((src.w>>8)&255)*.25,(src.w>>16)*.1,1);
    BrickOut o=boxFace(b,id&3,(code>>17)&7);
    o.size.w=(code>>24)*((code&0x800000u)?-1./255.:1./255.);
    uint level=(code>>20)&7;
    o.kind=level ? -float(16u<<level) : 0;
    return o;
}

float3 lodColor(float pitch) {
    if(pitch<1.5) return float3(.08,.94,.46);
    if(pitch<3) return float3(.08,.75,1);
    if(pitch<6) return float3(1,.83,.08);
    if(pitch<12) return float3(1,.31,.06);
    return float3(.8,.22,1);
}

float3 plastic(float3 base,float3 n,float3 v,float ao,float shine) {
#if PROBE == 1
    return base*ao;
#endif
    float3 l=eye.w?normalize(float3(-.6,eye.y>0?.87:-.87,.42)):sun;
    float3 h=normalize(l+v);
    float spec=pow(saturate(dot(n,h)),68)*.51;
    float3 env=lerp(float3(.49,.51,.59),float3(.705,.76,.81),n.y*.5+.5);
    float fresnel=pow(1-saturate(dot(n,v)),4);
    float3 color=base*(env+saturate(dot(n,l))*float3(.51,.443,.345));
    color+=shine*(spec+.085*fresnel+.026*pow(saturate(dot(n,h)),9));
    return color*ao;
}
Texture2D<float4> treeSites : register(t7);
// Local ambient occlusion, fading before the minimum forest draw distance.
float canopyLight(float3 p,float dist) {
    [branch] if(ranges.z==0 || dist>=105) return 1;
    float2 plot=(p.xz+options.y*.5)/20;
    float4 root=treeSites.Load(int3(floor(plot),0));
    if(!root.w || root.w>ranges.z) return 1;
    float2 edge=.5-abs(frac(plot)-.5);
    float r=distance(p.xz,root.xy);
    float cover=.25*(1-smoothstep(1,7.8,r))+.23*(1-smoothstep(.6,2.4,r));
    float opacity=1-2*(ceil(root.w)-root.w);
    return 1-cover*opacity*saturate(min(edge.x,edge.y)*12)*(1-smoothstep(.6,5,p.y-root.z))
                  *(1-smoothstep(79,105,dist));
}
float3 studColor(BrickOut i,float3 p,float3 n,float3 v,float dist) {
    float h=.2*i.size.y;
    float fillet=n.y>.5?.3-length(p.xz):h-p.y;
    float3 across=n.y>.5?float3(p.x,0,p.z)*3.333:float3(0,1,0);
    if(i.kind!=1)n=normalize(n+across*(1-smoothstep(0,.026,fillet))*.84);
    float ao=.93+.07*smoothstep(0,.038,p.y);
    float3 c=plastic(i.color.rgb,n,v,ao*i.color.a,1);
    // Keep shading and specular energy consistent as relief becomes subpixel.
    float3 flat=plastic(i.color.rgb,float3(0,1,0),v,i.color.a,1);
    c=lerp(flat,c,smoothstep(.02,.68,i.size.y));
    c*=canopyLight(i.world,dist);
    if(options.x) c=lerp(c,i.kind==1?float3(1,.31,.145):float3(.96,.75,.1),.7);
    return eye.w?c:air(c,dist,-v);
}

// Round the normal of a continuous, closed face. The narrow centre band
// reflects a soft overhead strip, fading before it becomes subpixel noise.
float3 rounded(float3 local,float3 extent,float3 face,float footprint,out float rim) {
    float3 edge=max(0,extent-abs(local));
    float3 w=(1-smoothstep(0,.036,edge))*(1-abs(face))*(1-smoothstep(.018,.073,footprint));
    rim=max(w.y,max(w.x,w.z));
    return .94*sign(local)*w;
}
float4 MovingPS(BrickOut i,nointerpolation float4 spin:TEXCOORD5):SV_TARGET {
    float3 v=eye.xyz-i.world;
    float dist=max(.001,length(v));
    v/=dist;
    float3 n=normalize(i.normal);
    float rim=0;
    float ao=i.kind==1 ? lerp(.93,1,smoothstep(0,.038,i.local.y)) : 1;
    if(i.kind!=1 && i.kind<4){
        float3 extent=i.size.xzy*.5;
        float3 face=turnBy(float4(-spin.xyz,spin.w),n);
        float3 bend=rounded(i.local+float3(0,extent.y,0),extent,face,dist*1.1547/options.w,rim);
        n=normalize(n+turnBy(spin,bend));
    }
    float3 c=plastic(i.color.rgb,n,v,ao*i.color.a,1)*canopyLight(i.world,dist);
    float3 mark=i.size.w>2.5?float3(.24,1,.70):float3(.27,.83,1);
    float attention=i.size.w>1.5?1:.64;
    float edge=max(rim,pow(1-saturate(dot(n,v)),4));
    float amount=attention*(.055+.81*edge)+(i.size.w>1.5?.085:0);
    c=lerp(c,mark,saturate(amount)*(1-smoothstep(24,62,dist)));
    return float4(air(c,dist,-v),1);
}
float4 PegPS(BrickOut i):SV_TARGET {
    float3 v=eye.xyz-i.world;
    float dist=length(v);
    return float4(studColor(i,i.local,normalize(i.normal),v/dist,dist),1);
}
float4 FadePegPS(BrickOut i,out uint mask:SV_Coverage):SV_TARGET {
    mask=coverMask(i.size.w,i.pos.xy)&coverMask(i.size.x,i.pos.yx+73);
    return PegPS(i);
}
// Use derivatives of continuous world coordinates. Wrapping before the sample
// would create a false derivative (and a mip seam) on every stud boundary.
float studRelief(float pitch,float sideView,float dist) {
    float err=pitch*max(.125,.065+.135*sideView)*lod.x;
    return smoothstep(.55,1.72,err)*(1-smoothstep(.70*ranges.x,ranges.x,dist));
}
void reliefMaterial(float2 uv,float3 v,float dist,inout float3 n,inout float ao) {
#if PROBE == 2
    return;
#endif
    if((uint(lod.w)&1)==0 && !eye.w) return;
    float pitch=options.w*.8660254/max(.001,dist);
    float volume=eye.w?1:lod.y*studRelief(pitch,length(v.xz),dist);
    float4 m=pattern.Sample(repeatCell,uv);
    float2 slope=(m.xy*2-1)*(1-volume);
    n=normalize(n+float3(slope.x,0,slope.y));
    // A flat or nearly flat cap must not inherit the dark contact patch
    // normally hidden underneath the opaque cylinder.
    ao*=lerp(m.w,m.z,smoothstep(.18,.85,volume));
}
float4 BrickPS(BrickOut i):SV_TARGET {
#if PROBE == 3
    return i.color;
#endif
    float3 v=eye.xyz-i.world;
    float dist=length(v);
    v/=dist;
    float3 n=i.normal;
    float footprint=max(.002,dist*(1.1547/options.w));
    float ao=1;
    if(n.y>.9) {
        if(i.kind!=3 && i.kind!=5)reliefMaterial(i.world.xz,v,dist,n,ao);
    }
    else if(n.y<-.9) ao=.94;
    // A broad bottom gradient used to paint a fake shadow even in mid-air.
    // Keep side faces clean. Only the edge and baked AO affect their shade.
    float3 extent=i.size.xzy*.5;
    float3 local=i.local+float3(0,extent.y,0);
    float rim=0;
    if(i.kind<4) n=normalize(n+rounded(local,extent,i.normal,footprint,rim));
    else n=normalize(n);
    float3 c=plastic(i.color.rgb,n,v,ao*i.color.a,1);
    c+=rim*(.026+.085*saturate(n.y+.15)*saturate(dot(n,v)+.15));
    c*=canopyLight(i.world,dist);
    if(options.x) return float4(lerp(c,lodColor(i.kind<0?(uint(-i.kind)&511)/16.:1),.78),1);
    return float4(eye.w?c:air(c,dist,-v),1);
}

float4 FadeBoxPS(BrickOut i,out uint mask:SV_Coverage):SV_TARGET {
    mask=i.kind<=-512?uint(abs(i.size.w)+noiseMask(i.pos.xy)):coverMask(abs(i.size.w),i.pos.xy);
    if(i.size.w<0) mask=~mask;
    return BrickPS(i);
}

// Intersect the clipped vertical cylinder in its local frame near the proxy,
// avoiding subtraction of two squared camera distances. Write the actual hit depth.
float4 CylinderPS(BrickOut i,out float depth:SV_DepthLessEqual,out uint mask:SV_Coverage):SV_TARGET {
    mask=coverMask(i.size.w,i.pos.xy)&~coverMask(i.size.x,i.pos.yx+73);
    if(!mask) discard;
    float3 v=eye.xyz-i.world;
    float dist=length(v);
    v/=dist;
    float3 p=i.local;
    float a=max(dot(v.xz,v.xz),1e-10);
    float b=dot(p.xz,v.xz);
    float det=b*b-a*(dot(p.xz,p.xz)-.09);
    float h=.2*i.size.y;
    if(lod.z>1) {
        // The orthogonal projection onto the plane normal to this pixel ray is
        // a rectangle with elliptical ends. Estimate signed distance to its rim
        // in world units, then quantize to the available MSAA coverage levels.
        float y=(abs(p.y-h*.5-v.y*b/a)-h*.5)*sqrt(a);
        float sine=max(abs(v.y),.002);
        float x2=max(0,.09-det/a);
        float t=max(y,0)/sine;
        float g=t/sine;
        float edge=min((.09-x2-t*t)*rsqrt(max(.09,x2+g*g))*.5,.3*sine-y);
        float pixels=edge*options.w*.8660254/dist;
        uint samples=(uint)round(lod.z*saturate(.5+pixels));
        mask&=(1u<<samples)-1;
        if(!mask) discard;
    } else if(det<0) discard;
    float root=sqrt(max(0,det));
    float2 radial=(float2(-root,root)-b)/a;
    float2 axial=(float2(0,h)-p.y)/((v.y>=0?1:-1)*max(abs(v.y),1e-7));
    float farT=max(axial.x,axial.y);
    float hit=min(radial.y,farT);
    float exitT=max(radial.x,min(axial.x,axial.y));
    if(hit<exitT) {
        if(lod.z<=1) discard;
        // Outside the centre ray, shade the closest point on the visible rim.
        hit=clamp(hit,radial.x,radial.y);
    }
    float3 q=p+v*hit;
    q.y=clamp(q.y,0,h);
    float3 n=hit==farT?float3(0,sign(v.y),0):float3(q.x,0,q.z)/.3;
    float4 clipPos=mul(float4(i.world+v*hit,1),vp);
    depth=min(i.pos.z,saturate(clipPos.z/max(1e-6,clipPos.w)));
    return float4(studColor(i,q,n,v,dist-hit),1);
}

struct GridOut {
    float4 pos:SV_POSITION;
    float3 world:TEXCOORD0;
    nointerpolation float2 level:TEXCOORD1;
    nointerpolation float3 normal:TEXCOORD2;
    nointerpolation uint material:TEXCOORD3;
    nointerpolation uint2 liningCell:TEXCOORD4;
};
float surface(int2 cell,int level,float morph) {
    // Center the low six material bits within half a plate of the
    // integer value. Higher levels retain round-to-nearest-even.
    float raw=heights.Load(int3(address(cell,level),level))*(65535./64.);
    float child=round(raw-(level==0?31.5/64.:0));
    if(level==4 || morph==0) return child*.4;
    float parent=round(heights.Load(int3(address(cell>>1,level+1),level+1))*(65535./64.));
    return lerp(child,parent,morph)*.4;
}
// Level 1 morph is nonzero only for CPU-certified uniform footprints.
// The same parent is used by the adjacent wall and by both vertical layers.
float2 vaultGap(int2 spot,uint level,float morph) {
    int2 cell=spot>>1;
    float2 gap=float2(vaultMap.Load(int3(address(cell,1),0)));
    [branch] if(level==1 && morph>0 && gap.y>0) {
        int2 parent=(cell & ~1)+1;
        float2 target=float2(vaultMap.Load(int3(address(parent,1),0)));
        if(target.y>0) gap=lerp(gap,target,morph);
    }
    return gap*.4;
}
// Tiles containing a vault use two disjoint prisms instead of a solid
// height field. Empty upper prisms collapse. Retain the underside seen from
// below, even when the neighbouring page is on another grid LOD.
GridOut vaultVertex(uint id,float4 patch,float morph,bool compact) {
    GridOut o;
    uint code=uint(-patch.z);
    bool upper=(code&32u)!=0u;
    uint stride=code&31u,level=firstbithigh(stride);
    uint index=compact?id/8:id/12,k=compact?id%8:id%12;
    uint parentCount=((code&64u)?8u:32u)>>level;
    uint count=(code&128u)?parentCount/2u:parentCount;
    int2 cell=int2(index%count,index/count);
    float2 origin=patch.xy+float2(cell)*stride;
    int2 at=int2(origin+options.y*.5)>>level;
    int2 sampleAt=(at<<level)+int(stride/2);
    // Test occupancy before loading a terrace or evaluating any wall.
    float2 gap=vaultGap(sampleAt,level,morph);
    bool hollow=gap.y>0;
    [branch] if(upper && !hollow) {
        GridOut empty=(GridOut)0;
        empty.pos=float4(0,0,-1,1);
        return empty;
    }
    float h=surface(at,level,morph);
    float top=upper?h:(hollow?gap.x:h);
    float bottom=upper?gap.y:min(top,0.);
    int2 dir=(selectedEye.xz-origin>stride*.5)?1:-1;
    int2 right=int2(dir.x,0),front=int2(0,dir.y);
    int2 a=dir.x==dir.y?right:front,b=dir.x==dir.y?front:right;
    // The compact index buffer reuses the top corners for the side quads.
    // Swap the horizontal basis and reverse both heights when looking up.
    bool underside=upper && selectedEye.y<bottom;
    if(underside) {int2 tmp=a;a=b;b=tmp;}
    float2 corner;
    float3 normal=float3(0,underside?-1:1,0);
    float y=underside?bottom:top;
    if(compact) {
        corner=(k==2 || k==3 || k==4 || k==5 || k==6)?a:-a;
        corner+=(k==1 || k==2 || k==5 || k==6 || k==7)?b:-b;
        if(k>=4) {
            int2 axis=k<6?a:b;
            normal=float3(axis.x,0,axis.y);
            y=underside?top:bottom;
        }
    } else {
        uint face=k/4;
        bool next=(k&2)!=0,high=((k+1)&2)!=0;
        corner=float2(next,underside?!high:high)*2-1;
        if(face!=0) {
            int2 outwards=face==1?right:front;
            corner=outwards+(next?1:-1)*float2(-outwards.y,outwards.x);
            normal=float3(outwards.x,0,outwards.y);
            y=high?top:bottom;
        }
    }
    // Collapse internal walls instead of rasterising each column to bedrock.
    // Both endpoints on an edge make the same decision. Page borders keep
    // a skirt because an adjacent grid may already use its parent elevation.
    if(normal.y==0 && (!compact || k>=4)) {
        int2 axis=int2(normal.xz);
        // Splitting a sparse roof must not introduce new skirt boundaries.
        int2 adj=cell+axis;
        if(code&128u) adj+=(int2(patch.xy+options.y*.5)&7)>>level;
        bool border=any(adj<0) || any(adj>=int(parentCount));
        int2 spot=sampleAt+axis*int(stride);
        float2 sideGap=vaultGap(spot,level,morph);
        float sideTop=surface(at+axis,level,morph);
        float floorY=(sideGap.y>0 && sideTop>=sideGap.y)?sideGap.x:sideTop;
        if(!upper && y==bottom) {
            y=min(top,floorY)-(border?min(160.,stride*5.+4.):0.);
        } else if(upper && !border) {
            bool enclosed=floorY>=top || (sideGap.y>0 && sideGap.y<=bottom && sideTop>=top);
            if(enclosed) y=underside?bottom:top;
        }
    }
    // 1 = floor, 2 = soffit, 3 = roof edge. The upper surface keeps
    // the original per-stud colour. In the compact path the provoking
    // vertex selects the constant material and normal of each triangle.
    o.liningCell=uint2(sampleAt>>1);
    o.material=hollow?(upper?(normal.y<0?2u:(normal.y==0?3u:0u)):1u):0u;
    float2 loc=origin+(.5+.5*corner)*stride;
    o.world=float3(loc.x,y,loc.y);
    o.pos=mul(float4(o.world,1),vp);o.normal=normal;
    o.level=float2(stride*(1+morph),patch.w);
    return o;
}
uint cavityDye(uint material,uint2 cell) {
    [branch] if(material==0) return 0u;
    // World::tintAtlas uses local coordinates, 16x16 cells per page.
    uint page=(cell.y>>4)*80u+(cell.x>>4);
    uint word=page*8u+((cell.y&15u)>>1);
    uint bit=1u<<(((cell.y&1u)<<4)|(cell.x&15u));
    uint2 header=vaultTint.Load(int3(word&1023u,word>>10,0));
    uint addr=header.y+countbits(header.x&(bit-1u));
    uint2 dyes=vaultTint.Load(int3(addr&1023u,addr>>10,0));
    return material==1?dyes.x:dyes.y;
}
// The four corners of each terrace have identical elevation. Supply the two
// potentially visible walls; skip internal faces by collapsing them to lines.
GridOut GridVS(uint id:SV_VertexID,float4 patch:PATCHDATA,float morph:MORPH) {
    GridOut o;
    [branch] if(patch.z<0) return vaultVertex(id,patch,morph,false);
    uint stride=uint(patch.z),level=firstbithigh(stride);
    uint count=32>>level, index=id/12,face=(id/4)%3;
    int2 cell=int2(index%count,index/count);
    float2 origin=patch.xy+float2(cell)*stride;
    int2 at=int2(origin+options.y*.5)>>level;
    float h=surface(at,level,morph);
    bool next=(id&2)!=0, high=((id+1)&2)!=0;
    float2 loc;
    float3 normal=float3(0,1,0);
    if(face==0) {
        loc=origin+float2(next,high)*stride;
    } else {
        int2 axis=face==1?int2(1,0):int2(0,1);
        int facing=dot(selectedEye.xz-origin,axis)>stride*.5?1:-1;
        int2 outward=axis*facing;
        normal=float3(outward.x,0,outward.y);
        float2 tangent=float2(-outward.y,outward.x);
        loc=origin+(.5+.5*outward+(next?.5:-.5)*tangent)*stride;
        if(!high) {
            int2 adj=cell+outward;
            // Another patch may use a different morph or resolution.
            bool boundary=any(adj<0) || any(adj>=int(count));
            float low=surface(at+outward,level,morph);
            h=boundary?min(h,low)-min(220.,stride*5.+4.):min(h,low);
        }
    }
    o.world=float3(loc.x,h,loc.y);
    o.pos=mul(float4(o.world,1),vp);
    o.level=float2(patch.z*(1+morph),patch.w);
    o.normal=normal;o.material=0u;o.liningCell=0u;
    return o;
}
// Rotate the terrace so vertices 3 -> 2 -> 1 trace the two visible
// walls in winding order, regardless of which quadrant contains the eye.
GridOut CompactVS(uint id:SV_VertexID,float4 patch:PATCHDATA,float morph:MORPH) {
    [branch] if(patch.z<0) return vaultVertex(id,patch,morph,true);
    uint level=firstbithigh(uint(patch.z)), count=32>>level;
    uint k=id&7,index=id>>3;
    int2 cell=int2(index&(count-1),index>>(5-level));
    float2 origin=patch.xy+float2(cell)*patch.z;
    int2 at=int2(origin+options.y*.5)>>level;
    float h=surface(at,level,morph);
    int2 dir=(selectedEye.xz-origin>patch.z*.5)?1:-1;
    int2 right=int2(dir.x,0),front=int2(0,dir.y);
    int2 a=dir.x==dir.y?right:front;
    int2 b=dir.x==dir.y?front:right;
    int2 corner=(k==2 || k==3 || k==4 || k==5 || k==6)?a:-a;
    corner+=(k==1 || k==2 || k==5 || k==6 || k==7)?b:-b;
    GridOut o;
    o.normal=float3(0,1,0);
    if(k>=4) {
        int2 axis=k<6?a:b;
        o.normal=float3(axis.x,0,axis.y);
        int2 adj=cell+axis;
        bool border=any(adj<0) || any(adj>=int(count));
        h=min(h,surface(at+axis,level,morph));
        if(border) h-=min(220.,patch.z*5.+4.);
    }
    float2 loc=origin+(.5+.5*corner)*patch.z;
    o.world=float3(loc.x,h,loc.y);
    o.pos=mul(float4(o.world,1),vp);
    o.level=float2(patch.z*(1+morph),patch.w);
    o.material=0u;o.liningCell=0u;
    return o;
}
// Read the actual bed pigment, independent of the current grid stride.
// Exact top paint includes accent colours that must not run down a cliff.
float4 wallPaint(uint column,float y,float4 cap) {
    uint top=column>>6;
    uint row=uint(clamp(top-y*2.5,0,63))+(top%3u==1u?64u:0u);
    float4 bed=wallLut.Load(int3(column&63u,row,0));
    return bed.a>0?float4(bed.rgb,cap.a*bed.a):cap;
}
// World-locked running bond. Fade to flat before the narrower axis
// aliases. Both horizontal periods divide the toroidal atlas.
float masonry(float2 p,float2 dp) {
    p.x=p.x*.25+frac(floor(p.y)*.5);
    float2 w=dp*float2(.25,1)+float2(.006,.018);
    float2 e=abs(frac(p+.5)-.5);
    float2 edge=saturate(1-e/w)*saturate(float2(.016,.052)/w);
    return 1-.22*max(edge.x,edge.y)*saturate(2-4*max(w.x,w.y));
}
float4 gridColor(GridOut i,bool seams) {
#if PROBE == 3
    return float4(1,1,1,1);
#endif
    float3 v=eye.xyz-i.world;
    float dist=length(v);
    v/=dist;
    float3 n=i.normal;
    float2 uv=i.world.xz-.5*n.xz;
    float footprint=dist*1.1547/options.w;
    float4 color;
    float ao=1;
    // Load the pigment of the brick bordering the void (including baked
    // light), never the roof's grass on a cave floor. A side sample is
    // inset into its own column, independent of the interpolation weight.
    int2 stud=int2(floor(uv+options.y*.5));
    int2 texel=address(stud,0);
    uint packed=cavityDye(i.material,i.liningCell);
    float4 lining=float4((packed>>uint4(0,8,16,24))&255u)*(1./255.);
    // Explicit gradients stay defined across a material transition.
    float2 tex=(i.world.xz+atlas.xy)/options.y+.5;
    float2 dx=ddx(tex),dz=ddy(tex);
    float2 stable=i.world.xz+atlas.xy;
    float2 tangent=abs(n.zx);
    float2 joint=n.y>.9?stable*float2(1,.5):float2(dot(stable,tangent),i.world.y/1.2);
    float2 gradient=fwidth(joint);
    if(n.y>.9) {
        if(i.material==1 && packed!=0) color=lining;
        else {
            float4 exact=paint.Load(int3(texel,0));
            color=lerp(exact,paint.SampleGrad(repeatCell,tex,dx,dz),smoothstep(.12,.44,footprint));
        }
        // Keep the pattern gradients continuous across the occupancy mask.
        float3 raised=n;
        float contact=1;
        reliefMaterial(uv,v,dist,raised,contact);
        if(i.material==1 || exposedStud(texel)){n=raised;ao=contact;}
    } else {
        uint column=columnAt(texel);
        color=wallPaint(column,i.world.y,paint.Load(int3(texel,0)));
        if(packed!=0) {
            if(i.material==3) {
                float y=(column>>6)*.4;
                color=lerp(color,lining,smoothstep(.8,2.4,y-i.world.y));
            } else color=lining;
        }
        if(n.y<-.9)ao=.94;
    }
    [branch] if(seams && lod.w>=2 && i.normal.y>=0)ao*=masonry(joint,gradient);
    float3 c=plastic(color.rgb,n,v,ao*color.a,1);
    c*=canopyLight(i.world,dist);
    if(options.x) return float4(lerp(c,lodColor(i.level.x),.78),1);
    return float4(air(c,dist,-v),1);
}

// Compile out both the joint pattern and its derivatives on distant
// batches. The lighting, wall dyes and canopy shading remain identical.
float4 PlainGridPS(GridOut i):SV_TARGET {return gridColor(i,false);}
float4 OpaqueGridPS(GridOut i):SV_TARGET {return gridColor(i,true);}
float4 GridPS(GridOut i,out uint mask:SV_Coverage):SV_TARGET {
    mask=~coverMask(i.level.y,i.pos.xy);
    return OpaqueGridPS(i);
}

struct ScreenOut {float4 pos:SV_POSITION;float2 uv:TEXCOORD;};
ScreenOut ScreenVS(uint id:SV_VertexID) {
    ScreenOut o;
    o.uv=float2((id<<1)&2,id&2);
    o.pos=float4(o.uv*float2(2,-2)+float2(-1,1),0,1);
    return o;
}
float hash2(float2 p) {
    float3 p3=frac(p.xyx*float3(.1031,.1030,.0973));
    p3+=dot(p3,p3.yzx+33.33);
    return frac((p3.x+p3.y)*p3.z);
}
float noise2(float2 p) {
    float2 u=frac(p); p=floor(p);
    u=u*u*(3-2*u);
    return lerp(lerp(hash2(p),hash2(p+float2(1,0)),u.x),
                lerp(hash2(p+float2(0,1)),hash2(p+1),u.x),u.y);
}
float4 SkyPS(ScreenOut i):SV_TARGET {
    if(eye.w) return float4(lerp(float3(.075,.105,.15),float3(.205,.264,.337),i.uv.y),1);
    float3 f=forward.xyz;
    float3 right=normalize(cross(float3(0,1,0),f)), up=cross(f,right);
    float2 xy=(i.uv*2-1)*float2(forward.w,-1);
    float3 dir=normalize(f+.57735027*(xy.x*right+xy.y*up));
    return float4(skyColor(dir),1);
}
float3 skyColor(float3 dir) {
    float y=saturate(dir.y);
    float3 color=lerp(horizon,float3(.19,.57,.895),sqrt(saturate(y*1.54)));
    float2 p=(dir.xz+float2(0,1.3))*float2(1.9,3.8)/(y+.2);
    float cloud=0;
    [branch] if(y>.048) cloud=noise2(p)*.51+noise2(p*2.1)*.27+noise2(p*5.7)*.15+noise2(p*15.1)*.07;
    color=lerp(color,float3(1,.993,.974),smoothstep(.55,.764,cloud)*smoothstep(.048,.25,y)*.76);
    float s=saturate(dot(dir,sun));
    return color+float3(1,.83,.5)*(.35*pow(s,12)+.85*smoothstep(.998,.999,s));
}
Texture2DMS<float> msZ : register(t9);
Texture2D<float> plainZ : register(t10);
float viewZ(int2 pos) {
    float z=lod.z>1?msZ.Load(pos,0):plainZ.Load(int3(pos,0));
    return .075*3500/(.075+z*(3500-.075));
}
// A single continuous sea surface. Intersect the view ray analytically for
// stable subpixel silhouettes, with depth-tested shallows and wave glints.
float4 OceanPS(ScreenOut i,out float depth:SV_Depth):SV_TARGET {
    float3 f=forward.xyz;
    float3 right=normalize(cross(float3(0,1,0),f)),up=cross(f,right);
    float2 xy=(i.uv*2-1)*float2(forward.w,-1);
    float3 ray=f+.57735027*(xy.x*right+xy.y*up);
    float t=(42.12-eye.y)/ray.y;
    if(t<=.075 || t>atlas.z) discard;
    float dist=t*length(ray);
    if(dist>=atlas.z) discard;
    float3 p=eye.xyz+ray*t;
    // Use the actual opaque fragment below this pixel (also edits, studs
    // and moving pieces), not a whole column under the surface intersection.
    float bottom=viewZ(int2(i.pos.xy));
    float path=eye.y<42.12?dist:max(0,bottom-t)*length(ray);
    depth=.075*(3500-t)/(t*(3500-.075));
    float2 q=p.xz+atlas.xy;
    float time=atlas.w;
    // Integer cycles per atlas width preserve wave phase across a rebase.
    float2 a=q*.00245436926;
    float2 drift=sin(a.xy*13+a.yx*17+time*.53);
    // Two periodic, warped wave trains avoid a uniform grid at grazing angles.
    drift+=.61*sin(a.yx*32-a.xy*19+sin(a.xy*12)+time*.62);
    drift+=.35*cos(a.xy*131-a.yx*34+time*.84);
    float2 wave=sin(a.xy*53+a.yx*127+time*float2(.84,-1.13)+drift*2.7)*.039;
    wave+=cos(a.yx*107-a.xy*241+time*.93+drift.yx)*.021;
    wave+=sin(a.xy*392+a.yx*611-time*1.52+drift*6)*.023*(1-smoothstep(42,250,dist));
    wave*=1-.88*smoothstep(.15,1.3,dist*dist/(max(abs(eye.y-42.12),1)*options.w*4));
    float3 normal=normalize(float3(wave.x,1,wave.y));
    float3 v=-normalize(ray);
    // A continuous guide from the already filtered 4x4 height mip softens
    // the 0.4-pitch steps. Large disagreements (edits, floating bricks, cliffs)
    // must use the visible fragment. Never wrap the atlas onto the horizon.
    [branch] if(eye.y>42.12 && path<32 && dist<900) {
        float bed=heights.SampleLevel(repeatCell,(p.xz+atlas.xy)/options.y+.5,2)*(65535.*.4/64.);
        float guide=max(0,42.12-bed)/max(.42,abs(v.y));
        float trust=(1-smoothstep(2.5,8,abs(guide-path)))*(1-smoothstep(20,32,path));
        path=lerp(path,guide,.78*trust*(1-smoothstep(820,900,dist)));
    }
    float absorption=1-exp2(-.156*path);
    float foam=(1-smoothstep(.1,1.45,path+wave.y*5))*saturate(.36+wave.x*5);
    float3 color=lerp(float3(.10,.79,.80),float3(.025,.32,.52),smoothstep(.0,1,absorption));
    float3 reflection=reflect(-v,normal);
    float fresnel=.09+.78*pow(1-saturate(abs(dot(normal,v))),4);
    color=lerp(color,lerp(horizon,float3(.24,.56,.81),saturate(reflection.y)),fresnel);
    color+=float3(1,.91,.7)*pow(saturate(dot(reflection,sun)),240)*.86;
    color=lerp(color,float3(.85,.98,.95),foam*.53);
    float transmission=.58*(1-absorption)*(1-fresnel);
    return float4(air(color,dist,-v),1-transmission);

}
float4 MenuPS(ScreenOut i):SV_TARGET {
    float2 scale=ranges.w?float2(1,1):float2(158./1134.,40./710.);
    return float4(hud.SampleLevel(linearClamp,i.uv*scale,0).rgb,.97);
}
float4 HudPS(ScreenOut i):SV_TARGET {
    float4 c=hud.SampleLevel(linearClamp,i.uv*float2(1,selectedEye.w),0);
    return float4(c.rgb,.90);
}
float4 TipsPS(ScreenOut i):SV_TARGET {
    return float4(hud.SampleLevel(linearClamp,float2(i.uv.x,(316+136*i.uv.y)/452.),0).rgb,.90);
}

// Reuse resident height/paint pages. A source texel can emit at most one
// instance per list. The UAV layout is identical to the CPU instance stream.
Buffer<float2> tileList : register(t4);
RWBuffer<uint4> generated : register(u0);
RWBuffer<uint> arguments : register(u1);
void appendStud(uint stream,float3 pos,uint rgba,float mesh,float relief) {
    uint index;
    InterlockedAdd(arguments[stream*5+1],1,index);
    index+=arguments[stream*5+4];
    generated[index*2]=uint4(asuint(pos),rgba);
    generated[index*2+1]=asuint(float4(mesh,relief,0,1));
}
[numthreads(8,8,1)]
void CullCS(uint3 tid:SV_DispatchThreadID) {
    float2 corner=tileList[tid.z]+tid.xy;
    int2 cell=address(int2(corner+options.y*.5),0);
    if(!exposedStud(cell)) return;
    float y=(columnAt(cell)>>6)*.4;
    float3 pos=float3(corner.x+.5,y,corner.y+.5);
    float3 center=pos+float3(0,.1,0);
    float3 toStud=center-eye.xyz;
    float d2=dot(toStud,toStud);
    if(d2>=ranges.x*ranges.x) return;
    if(ranges.y) {
        float4x4 mt=transpose(vp);
        [unroll] for(int j=0;j<6;++j) {
            float4 plane=j==4?mt[2]:mt[3]+((j&1)?-mt[j>>1]:mt[j>>1]);
            if(dot(float4(center,1),plane)<-.34*dot(abs(plane.xyz),1.0.xxx)) return;
        }
    }
    float d=sqrt(d2), vertical=toStud.y/max(d,.001);
    float pitch=options.w*.8660254/max(d,.01);
    float relief=studRelief(pitch,sqrt(max(0,1-vertical*vertical)),d);
    if(relief<.008) return;
    float mesh=d<.72?1:smoothstep(16,25,pitch*.6*lod.x);
    uint4 col=uint4(round(paint.Load(int3(cell,0))*255.));
    uint rgba=col.x|(col.y<<8)|(col.z<<16)|(col.w<<24);
    if(mesh>0) appendStud(mesh==1?0:1,pos,rgba,mesh,relief);
    if(mesh<1) appendStud(2,pos,rgba,mesh,relief);
}

// Separate far raster. Reconstruct only from distant terrain, never
// downsample foreground silhouettes or average sky into cliff colours.
Texture2D<float4> farColor : register(t5);
Texture2D<float> farDepth : register(t6);
float4 UpscalePS(ScreenOut i, out float z:SV_Depth, out uint mask:SV_Coverage):SV_TARGET {
    uint w,h;
    farColor.GetDimensions(w,h);
    float2 st=i.uv*float2(w,h)-.5;
    float2 t=frac(st);
    int2 base=int2(floor(st));
    float4 weights=float4((1-t.x)*(1-t.y),t.x*(1-t.y),(1-t.x)*t.y,t.x*t.y);
    float4 depths;
    int2 coords[4];
    [unroll] for(int j=0;j<4;++j) {
        coords[j]=clamp(base+int2(j&1,j>>1),0,int2(w,h)-1);
        depths[j]=farDepth.Load(int3(coords[j],0));
    }
    float coverage=dot(weights,sign(depths));
    uint samples=(uint)round(lod.z*coverage);
    mask=(1u<<samples)-1;
    if(!mask) discard;
    z=depths[(t.x>=.5?1:0)+(t.y>=.5?2:0)];
    if(z==0) z=max(max(depths.x,depths.y),max(depths.z,depths.w));
    weights*=saturate(1-abs(depths-z)*9/max(z,1.e-8));
    float3 accum=0;
    [unroll] for(int k=0;k<4;++k) accum+=farColor.Load(int3(coords[k],0)).rgb*weights[k];
    return float4(accum/max(dot(weights,1.0.xxxx),.0001),1);
}

BrickOut GhostVS(BrickIn b) {
    BrickOut o=BrickVS(b);
    o.pos.z+=o.pos.z*.0003;
    return o;
}
float4 GhostPS(BrickOut i):SV_TARGET {
    bool selected=i.size.w<0;
    bool valid=i.size.w>0;
    float3 accent=i.size.w< -1.5?float3(1,.36,.25):selected?float3(1,.77,.24):valid?float3(.36,1,.91):float3(1,.22,.18);
    float3 ext=i.size.xzy*.5;
    float3 q=ext-abs(i.local+float3(0,ext.y,0))+100*abs(i.normal);
    float3 screenDist=q/max(fwidth(i.local),.0001);
    float edge=min(screenDist.x,min(screenDist.y,screenDist.z));
    if(i.kind>=4) {
        float r=.49-length(i.local.xz);
        edge=abs(i.normal.y)>.5?r/max(fwidth(r),.0001):screenDist.y;
    }
    float stroke=i.kind!=1?1-smoothstep(selected?1.6:1.05,selected?2.9:2.1,edge):0;
    float3 base=lerp(i.color.rgb,accent,valid?.27:.65);
    base*=.88+.12*dot(sun,i.normal);
    float alpha=selected?.055:(valid?.24:.08);
    if(i.kind==1) alpha+=.07;
    return float4(lerp(base,accent,stroke),lerp(alpha,.96,stroke));
}

// Reconstruct the visible point at each pixel. This also previews the cut
// when the eye is inside the sphere or the radius reaches across a cliff.
float4 BrushPS(ScreenOut i):SV_TARGET {
    float2 pixel=abs(i.pos.xy-options.zw*.5);
    if(brush.w>0) {
        if(min(pixel.x,pixel.y)<1.9 && max(pixel.x,pixel.y)<8 && max(pixel.x,pixel.y)>2) {
            float c=min(pixel.x,pixel.y)<1?1:.05;
            return float4(c,c,c,.98);
        }
    }
    float radius=abs(brush.w);
    if(radius<.1) discard;
    float3 f=forward.xyz;
    float3 right=normalize(cross(float3(0,1,0),f)), up=cross(f,right);
    float2 xy=(i.uv*2-1)*float2(forward.w,-1);
    float3 ray=f+.57735027*(xy.x*right+xy.y*up);
    int2 pos=int2(i.pos.xy);
    float t=viewZ(pos);
    float3 p=eye.xyz+ray*t;
    float d=distance(p,brush.xyz);
    float width=max(.012,t*2.7/options.w);
    float ring=1-smoothstep(width*.33,width,abs(d-radius));
    float grid=1-smoothstep(.012,.036,abs(frac(p.y/1.2+.5)-.5));
    float3 toCentre=brush.xyz-eye.xyz;
    float tangent=dot(ray,toCentre)/dot(ray,ray);
    float silhouette=1-smoothstep(.1,1.5,abs(length(ray*tangent-toCentre)-radius)*options.w/max(.01,tangent));
    float alpha=(d<radius?(.22+.09*grid):0);
    if(tangent>0 && tangent<t) alpha=max(alpha,.8*silhouette);
    return float4(1,.34+.43*ring,.13+.14*ring,max(alpha,.93*ring));
}
