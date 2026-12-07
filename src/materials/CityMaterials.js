// City materials. One opaque material renders every building / road / debris surface by picking a
// layer of the shared texture arrays per vertex, and blends world-projected weathering masks on top.
import * as THREE from 'three';
import { LAYER_DEFS } from './layers.js';

const pad32 = (fn) => { const a = new Float32Array(32); LAYER_DEFS.forEach((d, i) => (a[i] = fn(d))); return a; };

export const COMMON_GLSL = /* glsl */`
float h21(vec2 p){p=fract(p*vec2(123.34,456.21));p+=dot(p,p+45.32);return fract(p.x*p.y);}
float h31(vec3 p){return h21(p.xy+vec2(p.z*17.13,p.z*3.71));}
// interior mapping: fake room behind a window. c = 0..1 position on the pane, vT = view vector in facade space
// (x along facade, y up, z out of the wall), ws = window size in metres. Returns emitted radiance.
vec3 interiorRoom(vec2 c, vec3 vT, float seed, vec2 ws, float night, float shop){
  vec3 d=-vT; d.x/=max(ws.x,.3); d.y/=max(ws.y,.3); d.z/=3.6;
  vec3 p=vec3(c,0.);
  float tx=d.x>0.?(1.-p.x)/max(d.x,1e-4):-p.x/min(d.x,-1e-4);
  float ty=d.y>0.?(1.-p.y)/max(d.y,1e-4):-p.y/min(d.y,-1e-4);
  float tz=1./max(-d.z,1e-4);
  float t=min(tx,min(ty,tz)); vec3 h=p+d*t;
  vec3 wall=mix(vec3(.82,.78,.7),vec3(.62,.7,.78),h21(vec2(seed,1.7)));
  wall=mix(wall,vec3(.75,.55,.42),step(.8,h21(vec2(seed,2.9))));
  vec3 floorC=mix(vec3(.35,.24,.15),vec3(.3,.3,.32),h21(vec2(seed,5.3)));
  vec3 col;
  if(t==tz){ col=wall*.9;
    float f=fract(h.x*1.7+seed*3.);if(h.y<.38&&f<.55)col*=.45; // furniture silhouettes
    if(h.y>.45&&h.y<.8&&abs(fract(h.x+seed)-.5)<.12)col=mix(col,vec3(.4,.35,.3),.6);
  } else if(t==ty){ col=d.y<0.?floorC*.6:vec3(.9)*(.75+.5*smoothstep(.25,.0,length(h.xz-vec2(.5,-.5))));
  } else col=wall*.72;
  col*=mix(1.,.45,clamp(-h.z,0.,1.));
  float blind=h21(vec2(seed,8.1))>.62?h21(vec2(seed,9.4))*.75:0.;
  if(c.y>1.-blind)col=vec3(.85,.82,.74)*(.9+.1*sin(c.y*120.));
  float lit=max(step(h21(vec2(seed,3.3)),mix(.28,.48,night)),shop);
  vec3 lightCol=mix(vec3(1.,.78,.5),vec3(.85,.92,1.),step(.65,h21(vec2(seed,4.4)))*(1.-shop));
  if(shop>.5){ // shop interior: counter / shelves bands and a warm ceiling light
    col=mix(col,vec3(.55,.4,.28),step(.35,h.y)*step(h.y,.42)*step(abs(h.z+.5),.5)*.8);
    col+=vec3(.5,.35,.2)*step(.55,h.y)*step(h.y,.62)*step(.5,h21(floor(h.xy*vec2(7.,1.))+seed))*.5;}
  return col*mix(vec3(.07),lightCol*mix(.75,2.4,night),lit)*mix(uDay,1.,max(night,shop*.55))+col*(1.-night)*uDay*.35;
}
float hh(float a,float b){return h21(vec2(a,b));}
vec3 pal(float t){return .5+.5*cos(6.2832*(t+vec3(0.,.33,.67)));}
float bx(vec2 p,vec2 lo,vec2 hi){return step(lo.x,p.x)*step(p.x,hi.x)*step(lo.y,p.y)*step(p.y,hi.y);}
float dsc(vec2 p,vec2 c,vec2 r){vec2 q=(p-c)/r;return step(dot(q,q),1.);}
// shelving: books (mode 0) or boxed goods (mode 1). m = (metres along pane, 0..1 height)
vec4 shelves(vec2 m,float v,float rowH,float colW,float mode){
  float row=floor(m.y/rowH), fy=fract(m.y/rowH), col=floor(m.x/colW), fx=fract(m.x/colW);
  if(fy<.09) return vec4(mode>.5?vec3(.92):vec3(.3,.19,.1),1.);
  float r=hh(col+row*13.,v*7.), ih=(.5+.42*r)*.9, w=mode>.5?.8:.9;
  if(hh(col,row+v*3.)<.09||(fy-.09)>ih||abs(fx-.5)>w*.5) return vec4(0.);
  vec3 c=mode>.5?mix(pal(hh(col,row*3.+v)),vec3(.95),.45*step(.5,r)):pal(hh(col,row*3.+v))*(.55+.4*r);
  return vec4(c,1.);
}
// props at a parallax depth. layer 0 = near plane (hanging / front items), 1 = floor furniture
vec4 shopMid(int t,float v,vec2 m,int layer,out vec3 emi){
  emi=vec3(0.); float x=m.x, y=m.y;
  if(layer==0){
    if(t==0||t==1||t==3||t==7||t==8){ // pendant lamps
      float sp=t==1?1.7:1.3, px=fract(x/sp+v), pc=floor(x/sp+v); float ly=.7+.12*hh(pc,v);
      float cord=bx(vec2(px,y),vec2(.495,ly),vec2(.505,1.));
      float shade=dsc(vec2(px,y),vec2(.5,ly),vec2(.09,.05))*step(y,ly+.02);
      emi=vec3(1.,.72,.4)*shade*(t>6?.3:1.2)*step(.2,hh(pc,2.));
      vec3 sc=t==7?vec3(.1,.35,.25):mix(vec3(.9,.6,.2),pal(v+hh(pc,5.)),.5);
      if(shade>.5) return vec4(sc,1.);
      if(cord>.5) return vec4(vec3(.05),1.);
    }
    if(t==2){ // mannequins
      float sp=2.6, px=fract(x/sp+v*.7), pc=floor(x/sp+v*.7);
      if(hh(pc,v*5.)>.35){
        vec2 p=vec2(px*sp-sp*.5,y); vec3 cl=pal(hh(pc,v)+v); float sk=step(.5,hh(pc,3.));
        float torso=bx(p,vec2(-.2,.3),vec2(.2,.62)), head=dsc(p,vec2(0.,.7),vec2(.085,.06));
        float skirt=bx(p,vec2(-.26,.14),vec2(.26,.3))*sk;
        float leg=bx(p,vec2(-.09,0.),vec2(.09,.3))*(1.-sk);
        float stand=bx(p,vec2(-.012,0.),vec2(.012,.3));
        if(torso+skirt>.5) return vec4(cl,1.);
        if(leg>.5) return vec4(cl*.7,1.);
        if(head+stand>.5) return vec4(vec3(.82,.8,.78),1.);
      }
    }
    if(t==4){ vec2 q=vec2(fract(x/2.2),y); // display table with stacked books
      if(bx(q,vec2(.1,0.),vec2(.9,.22))>.5) return vec4(y>.18?vec3(.35,.22,.12):pal(hh(floor(x*7.),v))*.8,1.); }
    if(t==5){ float px=fract(x/.55), pc=floor(x/.55); vec2 q=vec2(px,y); // front buckets with flowers
      if(bx(q,vec2(.18,0.),vec2(.82,.1))>.5) return vec4(vec3(.5,.55,.6),1.);
      if(dsc(q,vec2(.5,.2),vec2(.38,.16))*step(.1,y)>.5){ float dots=step(.62,h21(floor(q*9.)+pc)); return vec4(mix(vec3(.12,.4,.12),pal(hh(pc,v)),dots),1.);} }
    if(t==6){ float px=fract(x/2.4+v); // aisle signs
      if(bx(vec2(px,y),vec2(.3,.82),vec2(.7,.92))>.5){ emi=vec3(0.,.25,.12); return vec4(.1,.6,.35,1.);} }
    if(t==9){ float px=fract(x/3.5+v), pc=floor(x/3.5+v); // planters
      if(hh(pc,1.)>.4){ vec2 q=vec2(px,y);
        if(bx(q,vec2(.42,0.),vec2(.58,.1))>.5) return vec4(vec3(.7,.68,.62),1.);
        if(dsc(q,vec2(.5,.2),vec2(.1,.12))*step(.1,y)>.5) return vec4(vec3(.15,.42,.15)*(.7+.5*hh(floor(y*20.),pc)),1.);} }
    return vec4(0.);
  }
  if(t==0||t==3){ // counter + display
    float cx=floor(x/1.1), fx=fract(x/1.1);
    if(y<.34){ vec3 wd=t==3?vec3(.9,.82,.7):mix(vec3(.4,.24,.12),vec3(.18,.3,.34),step(.5,v));
      return vec4(wd*(.8+.2*step(.5,fract(x*2.7))),1.);}
    if(y<.37) return vec4(vec3(.85),1.);
    if(y<.55){ vec2 q=vec2(fx,y);
      if(t==3){ if(dsc(q,vec2(.5,.42),vec2(.34,.06+.03*hh(cx,v)))>.5) return vec4(mix(vec3(.7,.42,.18),vec3(.9,.7,.4),hh(cx,9.)),1.);}
      else { if(step(.55,hh(floor(x/2.2),v))*bx(vec2(fract(x/2.2),y),vec2(.2,.37),vec2(.5,.55))>.5) return vec4(vec3(.6,.62,.65),1.);
        if(bx(q,vec2(.3,.37),vec2(.5,.45))>.5) return vec4(vec3(.95),1.);} }
    return vec4(0.);
  }
  if(t==1){ float sp=1.5, px=fract(x/sp), pc=floor(x/sp); vec2 q=vec2(px,y); // tables + chairs
    vec3 cl=mix(vec3(.9,.9,.88),vec3(.55,.12,.1),step(.5,v));
    if(bx(q,vec2(.3,.3),vec2(.7,.34))>.5) return vec4(cl,1.);
    if(bx(q,vec2(.49,0.),vec2(.51,.3))>.5) return vec4(vec3(.15),1.);
    if(bx(q,vec2(.1,.18),vec2(.2,.22))+bx(q,vec2(.8,.18),vec2(.9,.22))>.5) return vec4(vec3(.25,.16,.1),1.);
    if(bx(q,vec2(.1,.2),vec2(.14,.5))*step(.3,hh(pc,2.))+bx(q,vec2(.86,.2),vec2(.9,.5))>.5) return vec4(vec3(.25,.16,.1),1.);
    return vec4(0.);
  }
  if(t==2){ float sp=1.6, px=fract(x/sp), pc=floor(x/sp); vec2 q=vec2(px,y); // clothing racks
    float rail=bx(q,vec2(.05,.6),vec2(.95,.612)), leg=bx(q,vec2(.05,0.),vec2(.065,.6))+bx(q,vec2(.935,0.),vec2(.95,.6));
    float gx=floor(px*13.), gl=.18+.2*hh(gx+pc*13.,v);
    if(bx(q,vec2(.08,.6-gl),vec2(.92,.6))*step(fract(px*13.),.8)>.5) return vec4(pal(hh(gx+pc*13.,v*3.))*(.65+.35*hh(gx,2.)),1.);
    if(rail+leg>.5) return vec4(vec3(.7),1.);
    return vec4(0.);
  }
  if(t==4||t==6){ float sp=t==4?2.4:2.0, px=fract(x/sp), pc=floor(x/sp); // freestanding shelf unit
    if(px>.1&&px<.9&&y<.82&&hh(pc,v)>.2) return shelves(vec2((px-.1)*sp,y*.8),v+pc,.13,t==4?.05:.14,t==4?0.:1.);
    return vec4(0.);
  }
  if(t==5){ float sp=1.2, px=fract(x/sp), pc=floor(x/sp); // tiered flower stands
    float tier=floor(y/.17);
    if(step(.3,hh(pc,v))>.5&&y<.55){ if(fract(y/.17)<.1) return vec4(vec3(.45,.3,.18),1.);
      float dots=step(.55,h21(floor(vec2(x*12.,y*11.))+pc)); if(abs(px-.5)<.4-.05*tier) return vec4(mix(vec3(.1,.38,.12),pal(hh(pc*7.+tier,v)),dots),1.);}
    return vec4(0.);
  }
  if(t==7){ // long teller counter with glass screen
    if(y<.38) return vec4(vec3(.22,.13,.07)*(.8+.2*step(.5,fract(x*2.))),1.);
    if(y<.4) return vec4(vec3(.75,.7,.6),1.);
    if(bx(vec2(fract(x/1.6),y),vec2(.48,.4),vec2(.52,.7))>.5) return vec4(vec3(.65,.6,.5),1.);
    if(y<.7) return vec4(vec3(.7,.85,.9),.14);
    return vec4(0.);
  }
  if(t==8){ float sp=1.7, px=fract(x/sp), pc=floor(x/sp); vec2 q=vec2(px,y); // barber chairs
    vec3 lc=mix(vec3(.55,.08,.08),vec3(.08,.12,.3),step(.5,v));
    if(bx(q,vec2(.3,.2),vec2(.7,.3))>.5) return vec4(lc,1.);
    if(bx(q,vec2(.32,.3),vec2(.68,.62))*step(.1,hh(pc,1.)+.4)>.5) return vec4(lc*.9,1.);
    if(bx(q,vec2(.47,0.),vec2(.53,.2))+bx(q,vec2(.3,0.),vec2(.7,.04))>.5) return vec4(vec3(.7),1.);
    if(bx(q,vec2(.3,.3),vec2(.34,.4))+bx(q,vec2(.66,.3),vec2(.7,.4))>.5) return vec4(vec3(.15),1.);
    return vec4(0.);
  }
  if(t==9){ float px=fract(x/3.4+v), pc=floor(x/3.4+v); vec2 q=vec2(px,y); // reception desk / pillars
    if(bx(q,vec2(.2,0.),vec2(.8,.36))>.5) return vec4(mix(vec3(.85,.84,.8),vec3(.18,.18,.2),step(.5,v))*(.8+.2*step(.5,fract(q.x*8.))),1.);
    if(bx(q,vec2(.2,.36),vec2(.8,.39))>.5) return vec4(vec3(.15),1.);
    if(hh(pc,2.)>.5&&bx(q,vec2(.9,0.),vec2(.97,1.))>.5) return vec4(vec3(.75,.74,.7),1.);
    return vec4(0.);
  }
  return vec4(0.);
}
// back wall decoration
vec4 shopBack(int t,float v,vec2 m,out vec3 emi){
  emi=vec3(0.); float x=m.x, y=m.y;
  if(t==0||t==1||t==3){
    float sp=t==1?3.:2.4, px=fract(x/sp), pc=floor(x/sp);
    if(bx(vec2(px,y),vec2(.18,.5),vec2(.82,.88))>.5){ float ln=step(.45,fract(y*17.))*step(.5,hh(floor(px*9.),floor(y*17.)+pc));
      return vec4(mix(vec3(.08,.1,.09),vec3(.9),ln*.8),1.);}
    if(t==1&&bx(vec2(fract(x/1.2),y),vec2(.3,.3),vec2(.7,.6))>.5) return vec4(pal(hh(floor(x/1.2),v)),1.);
    if(t==0&&y<.45&&y>.3&&abs(fract(x/1.5)-.5)<.4) return vec4(vec3(.65,.45,.28)*(.7+.3*step(.5,fract(y*20.))),1.);
  } else if(t==2){ vec4 s=shelves(vec2(x,y*.9),v,.18,.35,1.);
    if(y<.9&&y>.12) return vec4(pal(hh(floor(x*3.),floor(y*7.)+v))*.8+.15,s.a*.9);
  } else if(t==4){ if(y<.97) return shelves(vec2(x,y),v,.13,.05,0.);
  } else if(t==5){
    if(y>.25&&y<.8&&abs(fract(x/1.4)-.5)<.45){ float r=floor(y/.17); if(fract(y/.17)<.1) return vec4(vec3(.8),1.);
      float dots=step(.6,h21(floor(vec2(x*10.,y*10.))+v)); return vec4(mix(vec3(.12,.4,.14),pal(hh(floor(x*3.),r+v)),dots),1.);}
  } else if(t==6){ vec4 s=shelves(vec2(x,y*.78),v,.13,.14,1.); if(y<.78) return s;
    vec2 q=vec2(fract(x/3.)-.5,y-.88); float cr=max(bx(q,vec2(-.04,-.1),vec2(.04,.1)),bx(q,vec2(-.1,-.04),vec2(.1,.04)));
    if(cr>.5){ emi=vec3(.1,.8,.4)*.8; return vec4(.1,.8,.4,1.);}
  } else if(t==7){ float st=floor(x/.25); if(y>.15) return vec4(vec3(.28,.17,.09)*(.75+.25*hh(st,v)),.5+.5*step(.3,fract(x/.25)));
  } else if(t==8){ float px=fract(x/1.7);
    if(y>.3&&y<.82){ if(px>.12&&px<.88){ vec3 g=vec3(.7,.82,.9)*(.8+.3*px); emi=g*.25; return vec4(g,1.);} return vec4(vec3(.1),1.);}
  } else if(t==9){ float px=fract(x/3.2+v*.3);
    if(bx(vec2(px,y),vec2(.3,0.),vec2(.7,.8))>.5) return vec4(mix(vec3(.65,.67,.7)*(.85+.15*step(.5,fract(y*3.))),vec3(.1),step(abs(px-.5),.008)),1.);
    if(bx(vec2(px,y),vec2(.46,.82),vec2(.54,.88))>.5){ emi=vec3(.5,.3,.1); return vec4(1.,.6,.2,1.);} }
  return vec4(0.);
}
// shop interior: box raycast + two parallax prop layers. lit scales brightness (1 for real shops)
vec3 shopRoom(vec2 c,vec3 vT,float type,float v,vec2 ws,float night,float lit){
  int t=int(type+.5);
  vec3 d=-vT; d.x/=max(ws.x,.3); d.y/=max(ws.y,.3); d.z/=3.6;
  vec3 p=vec3(c,0.);
  float tx=d.x>0.?(1.-p.x)/max(d.x,1e-4):-p.x/min(d.x,-1e-4);
  float ty=d.y>0.?(1.-p.y)/max(d.y,1e-4):-p.y/min(d.y,-1e-4);
  float dz=max(-d.z,1e-4), tz=1./dz;
  float t0=min(tx,min(ty,tz)); vec3 h=p+d*t0;
  vec3 wall,fl1,fl2,lightCol; float tile=.4; bool checker=false;
  vec3 hue=pal(v+float(t)*.13);
  if(t==0){wall=mix(vec3(.75,.55,.38),vec3(.4,.5,.42),step(.5,v));fl1=vec3(.4,.26,.15);fl2=vec3(.33,.2,.11);lightCol=vec3(1.,.74,.45);tile=.3;}
  else if(t==1){wall=mix(vec3(.55,.2,.16),vec3(.3,.34,.24),step(.5,v));fl1=vec3(.9);fl2=vec3(.15);lightCol=vec3(1.,.7,.4);tile=.45;checker=true;}
  else if(t==2){wall=mix(vec3(.9,.88,.84),hue*.8+.2,.35);fl1=vec3(.7,.55,.4);fl2=vec3(.62,.48,.34);lightCol=vec3(1.,.97,.92);tile=.3;}
  else if(t==3){wall=vec3(.92,.84,.7);fl1=vec3(.85,.8,.72);fl2=vec3(.6,.35,.22);lightCol=vec3(1.,.8,.55);tile=.4;checker=true;}
  else if(t==4){wall=vec3(.4,.26,.15);fl1=vec3(.28,.17,.09);fl2=vec3(.22,.13,.07);lightCol=vec3(1.,.8,.5);tile=.25;}
  else if(t==5){wall=mix(vec3(.82,.88,.8),vec3(.9,.82,.85),step(.5,v));fl1=vec3(.55,.55,.52);fl2=vec3(.45,.46,.44);lightCol=vec3(1.,.97,.88);tile=.5;checker=true;}
  else if(t==6){wall=vec3(.92,.94,.95);fl1=vec3(.88,.9,.9);fl2=vec3(.78,.8,.82);lightCol=vec3(.9,.97,1.);tile=.5;checker=true;}
  else if(t==7){wall=vec3(.45,.32,.2);fl1=vec3(.82,.8,.76);fl2=vec3(.3,.3,.32);lightCol=vec3(.92,.96,1.);tile=.6;checker=true;}
  else if(t==8){wall=mix(vec3(.2,.3,.35),vec3(.35,.2,.18),step(.5,v));fl1=vec3(.92);fl2=vec3(.1);lightCol=vec3(1.,.95,.88);tile=.35;checker=true;}
  else {wall=vec3(.78,.76,.72);fl1=vec3(.85,.84,.8);fl2=vec3(.35,.36,.38);lightCol=vec3(1.,.96,.9);tile=.8;checker=true;}
  vec3 emi=vec3(0.), col;
  if(t0==tz){ vec3 e; vec4 b=shopBack(t,v,vec2(h.x*ws.x,h.y),e); col=mix(wall,b.rgb,b.a)*.92; emi+=e*b.a; }
  else if(t0==ty){
    if(d.y<0.){ vec2 g=floor(vec2(h.x*ws.x,-h.z*3.6)/tile);
      col=(checker?mix(fl1,fl2,mod(g.x+g.y,2.)):mix(fl1,fl2,step(.5,fract(h.x*ws.x/tile*.5+g.y*.37))))*.75; }
    else { col=vec3(.88)*(.65+.55*smoothstep(.3,.0,length(vec2((h.x-.5)*ws.x*.5,h.z+.5))));
      emi+=lightCol*.25*step(abs(fract(h.z*2.5)-.5),.12)*step(abs(h.x-.5),.38); }
  } else col=wall*.7;
  col*=mix(1.,.5,clamp(-h.z,0.,1.));
  float tB=.42/dz;
  if(tB<t0){ vec3 hb=p+d*tB; vec3 e; vec4 s=shopMid(t,v,vec2(hb.x*ws.x,hb.y),1,e); col=mix(col,s.rgb*.75,s.a); emi=mix(emi,e,step(.5,s.a)); }
  float tA=.17/dz;
  if(tA<t0){ vec3 ha=p+d*tA; vec3 e; vec4 s=shopMid(t,v,vec2(ha.x*ws.x,ha.y),0,e); col=mix(col,s.rgb*.9,s.a); emi=mix(emi,e,step(.5,s.a)); }
  float k=mix(1.5,2.4,night);
  return (col*lightCol*k*mix(uDay,1.,max(night,.55))+emi*2.)*lit+col*(1.-night)*uDay*.2;
}
// procedural window grid of the facade (LOD / debris surfaces). F = (bay, floorH, groundH, style)
float facadeWindow(vec2 f, vec4 F, out vec2 cuv, out vec2 cid, out vec2 ws, out float edge){
  float bay=F.x, fh=F.y, gh=F.z, st=F.w; float u=f.x, v=f.y;
  float fu=fract(u/bay), ci=floor(u/bay), fv, fi, ch, ww, wh, sill;
  if(v<gh){fi=0.;fv=v/gh;ch=gh;ww=.8;wh=.72;sill=.06;}
  else{fi=1.+floor((v-gh)/fh);fv=fract((v-gh)/fh);ch=fh;
    if(st<1.5){ww=.46;wh=.56;sill=.28;}else if(st<2.5){ww=.88;wh=.46;sill=.3;}else{ww=.96;wh=.8;sill=.1;}}
  vec2 lo=vec2(.5-ww*.5,sill), hi=vec2(.5+ww*.5,sill+wh), q=vec2(fu,fv);
  cuv=(q-lo)/(hi-lo); cid=vec2(ci,fi); ws=vec2(ww*bay,wh*ch);
  vec2 e=min(q-lo,hi-q)*vec2(bay,ch); edge=min(e.x,e.y);
  return step(0.,edge);
}
`;

const VERT_DECL = /* glsl */`
attribute float aLayer; attribute vec3 aTint; attribute vec4 aFacade; attribute float aSeed; attribute float aBase;
flat varying float cLayer; flat varying vec4 cFacade; flat varying float cSeed;
varying vec2 cUv; varying vec3 cTint; varying vec3 cWP; varying vec3 cWN; varying float cBase;
`;
const VERT_BODY = /* glsl */`
{ vec4 wp=vec4(transformed,1.); vec3 wn=objectNormal;
  #ifdef USE_INSTANCING
  wp=instanceMatrix*wp; wn=mat3(instanceMatrix)*wn;
  #endif
  wp=modelMatrix*wp; cWP=wp.xyz; cWN=normalize(mat3(modelMatrix)*wn);
  cUv=uv; cLayer=aLayer; cTint=aTint; cFacade=aFacade; cSeed=aSeed; cBase=aBase; }
`;
const FRAG_DECL = /* glsl */`
precision highp sampler2DArray;
uniform sampler2DArray uAlb, uNrm; uniform sampler2D uGrime;
uniform float uTile[32], uMetal[32], uAnti[32];
uniform float uTaaFrame, uWeather, uDay, uNormalStr, uNight, uWet, uDetail, uPom[32], uPomOn, uLodDist, uLodBand;
flat varying float cLayer; flat varying vec4 cFacade; flat varying float cSeed;
varying vec2 cUv; varying vec3 cTint; varying vec3 cWP; varying vec3 cWN; varying float cBase;
` + COMMON_GLSL;

const FRAG_SURFACE = /* glsl */`
float wRough, wMetal, wAO; vec3 wN, wEmis = vec3(0.);
{
  int Li = int(cLayer + .5); float Lf = float(Li);
  vec2 tuv = cUv / uTile[Li];
  vec3 N = normalize(cWN); float vert = 1. - abs(N.y), hor = smoothstep(.7, .95, N.y);
  float camD = length(cameraPosition - cWP);
  #if defined(LOD_DETAIL) || defined(LOD_FADEOUT)
  { // dithered cross-fade between LOD0 and LOD1 (complementary per pixel, no popping)
    float x = clamp((camD - (uLodDist - uLodBand)) / uLodBand, 0., 1.);
    // interleaved gradient noise, rotated every frame so TAA integrates it into a smooth blend
    float n = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(.06711056, .00583715))) + uTaaFrame * .61803);
    #ifdef LOD_DETAIL
    if (n < x) discard;
    #else
    if (n >= x) discard;
    #endif
  }
  #endif
  // parallax occlusion mapping: virtual micro-geometry on near surfaces (layer height in alb.a)
  float pomD = uPom[Li] * uPomOn;
  if (pomD > 0. && camD < 28.) {
    vec3 dp1 = dFdx(cWP), dp2 = dFdy(cWP); vec2 du1 = dFdx(cUv), du2 = dFdy(cUv);
    vec3 p2 = cross(dp2, N), p1 = cross(N, dp1);
    vec3 Tg = p2 * du1.x + p1 * du2.x, Bg = p2 * du1.y + p1 * du2.y;
    float im = inversesqrt(max(max(dot(Tg, Tg), dot(Bg, Bg)), 1e-12)); Tg *= im; Bg *= im;
    vec3 Vw = normalize(cameraPosition - cWP), Vt = vec3(dot(Vw, Tg), dot(Vw, Bg), dot(Vw, N));
    float fade = 1. - smoothstep(16., 28., camD);
    vec2 shift = Vt.xy / max(Vt.z, .2) * pomD / uTile[Li] * fade;
    vec2 gx = dFdx(tuv), gy = dFdy(tuv);
    float nL = mix(22., 8., camD / 28.), step1 = 1. / nL, cur = 0.;
    vec2 uvP = tuv, prevUv = tuv; float depthAt = 1. - textureGrad(uAlb, vec3(tuv, Lf), gx, gy).a, prevD = depthAt;
    for (int i = 0; i < 24; i++) {
      if (cur >= depthAt || float(i) >= nL) break;
      prevUv = uvP; prevD = depthAt - cur;
      uvP -= shift * step1; cur += step1;
      depthAt = 1. - textureGrad(uAlb, vec3(uvP, Lf), gx, gy).a;
    }
    float after = depthAt - cur, w = after / (after - prevD + 1e-5);
    tuv = mix(uvP, prevUv, clamp(w, 0., 1.));
  }
  vec4 gM = texture2D(uGrime, cWP.xz * (1. / 83.) + cWP.y * (1. / 131.));
  vec4 A = texture(uAlb, vec3(tuv, Lf)), Nn = texture(uNrm, vec3(tuv, Lf));
  if (uAnti[Li] > .5) { // anti-tiling: blend a rotated, rescaled second sample through a macro mask
    vec2 t2 = mat2(.8, -.6, .6, .8) * tuv * .63 + vec2(.37, .71);
    float b = smoothstep(.38, .62, gM.g);
    A = mix(A, texture(uAlb, vec3(t2, Lf)), b); Nn = mix(Nn, texture(uNrm, vec3(t2, Lf)), b);
  }
  // close-range detail: same layer at ~4.4x frequency, faded out with distance
  float dF = (1. - smoothstep(6., 34., camD)) * uDetail;
  if (dF > .01) {
    vec2 duv = mat2(.6, .8, -.8, .6) * tuv * 4.37 + .5;
    vec4 Ad = texture(uAlb, vec3(duv, Lf)), Nd = texture(uNrm, vec3(duv, Lf));
    A.rgb *= mix(1., .72 + .56 * Ad.a, dF * .55);
    Nn.rg = mix(Nn.rg, clamp(Nn.rg + (Nd.rg - .5) * .7, 0., 1.), dF);
    Nn.a *= mix(1., .8 + .2 * Nd.a, dF);
  }
  vec3 alb = A.rgb * cTint * (.9 + .2 * gM.a);
  float hgt = A.a; wRough = Nn.b; wAO = Nn.a; wMetal = uMetal[Li];
  vec2 nxy = Nn.rg * 2. - 1.; wN = vec3(nxy * uNormalStr, sqrt(max(1. - dot(nxy, nxy), 0.)));

  // ---- weathering masks (world projected): rain streaks, ground splash, roof grime, cavity dirt, moss
  float hL = cWP.y - cBase;
  vec2 fuv = vec2(cUv.x, hL);
  vec4 gS = texture2D(uGrime, vec2(fuv.x / 4.3, fuv.y / 17.));
  vec4 gB = texture2D(uGrime, (vert > .5 ? fuv : cWP.xz) / 7.3);
  float streak = gS.r * vert * smoothstep(1., 8., hL);
  float splash = (1. - smoothstep(.2, 2.6, hL)) * vert * (.45 + .55 * gB.g);
  float roofDirt = (1. - vert) * smoothstep(.45, .8, gB.g) * .7 * step(1., hL);
  float cav = (1. - wAO) * 1.3;
  float dirt = clamp((streak * .85 + splash + roofDirt + cav * (Li == 9 ? .12 : .45)) * uWeather, 0., 1.); // 9 = asphalt
  dirt = clamp(dirt * (1.2 - hgt * .45), 0., 1.); // settles into low areas first
  alb = mix(alb, alb * vec3(.66, .6, .52), dirt * .7);
  wRough = clamp(wRough + dirt * .08 - streak * uWeather * .12, .04, 1.);
  float moss = (1. - smoothstep(0., 1.4, hL)) * vert * smoothstep(.55, .78, gB.b) * uWeather * step(Lf, 2.5);
  alb = mix(alb, vec3(.12, .16, .07), moss * .6);
  float puddleBias = 0.;

  // ---- road surface: markings, crosswalks, stop lines, tyre tracks, oil, gutter grime
  if (cFacade.w < -.5) {
    int fl = int(-cFacade.w - 1. + .5);
    bool ave = (fl & 1) != 0, xa = (fl & 2) != 0, xb = (fl & 4) != 0, cob = (fl & 8) != 0;
    float u = cUv.x, v = cUv.y, len = cFacade.x, hw = cFacade.y * .5, lanes = cFacade.z;
    float park = cFacade.y >= 11. ? 2.5 : 0., laneW = (hw - park) / lanes, au = abs(u);
    float aa = max(fwidth(u), fwidth(v)) * .75 + .004;
    float dStart = v, dEnd = len - v;
    bool zoneA = xa && dStart < 5.2, zoneB = xb && dEnd < 5.2;
    // tyre tracks & oil drip line per driving lane
    if (au < hw - park) {
      float ll = mod(au, laneW) - laneW * .5;
      float tt = exp(-pow((abs(ll) - .85) / .33, 2.));
      float oil = exp(-pow(ll / .45, 2.)) * smoothstep(.35, .75, gB.g);
      alb *= (1. - .16 * tt) * (1. - .28 * oil);
      wRough = clamp(wRough - .14 * tt - .22 * oil, .05, 1.);
    } else alb *= .95 + .05 * gB.b; // parking lane: patchier
    float gut = smoothstep(hw - .9, hw - .1, au);
    alb = mix(alb, alb * vec3(.62, .58, .52), gut * .7); wRough = mix(wRough, .95, gut * .4); puddleBias += gut * .3;
    // paint
    float paintW = 0., paintY = 0.;
    float band12 = 1. - smoothstep(.06 - aa, .06 + aa, abs(au - .2));
    if (!zoneA && !zoneB && (fl & 16) != 0) { // one-way carriageway (ramps, roundabout ring): white edge lines, dashed white divider
      paintW = max(paintW, 1. - smoothstep(.07 - aa, .07 + aa, abs(au - (hw - .45))));
      if (lanes > 1.5) paintW = max(paintW, (1. - smoothstep(.065 - aa, .065 + aa, au)) * step(fract(v / 9.), .4));
    } else if (!zoneA && !zoneB) {
      if (ave) paintY = max(paintY, band12);
      else { float dash = step(fract(v / 9.), .38); paintY = max(paintY, (1. - smoothstep(.07 - aa, .07 + aa, au)) * dash); }
      for (int k = 1; k < 4; k++) {
        if (float(k) >= lanes) break;
        float x = float(k) * laneW, dash = step(fract(v / 9. + .3), .33);
        paintW = max(paintW, (1. - smoothstep(.065 - aa, .065 + aa, abs(au - x))) * dash);
      }
      if (park > 0.) paintW = max(paintW, 1. - smoothstep(.06 - aa, .06 + aa, abs(au - (hw - park))));
    }
    for (int e = 0; e < 2; e++) {
      bool on = e == 0 ? xa : xb; if (!on) continue;
      float d = e == 0 ? dStart : dEnd;
      // zebra crossing (bars parallel to traffic)
      float zebra = step(fract(u / 1.1 + .25), .5) * step(au, hw - .5);
      float inZ = smoothstep(.8 - aa, .8 + aa, d) * (1. - smoothstep(3.9 - aa, 3.9 + aa, d));
      paintW = max(paintW, zebra * inZ);
      // stop line on the approaching side (right-hand traffic)
      bool approach = e == 1 ? u > 0. : u < 0.;
      float sl = (1. - smoothstep(.22 - aa, .22 + aa, abs(d - 4.75))) * step(.1, au) * step(au, hw - park);
      if (approach) paintW = max(paintW, sl);
    }
    float wear = smoothstep(.15, .55, gB.b * .7 + texture2D(uGrime, vec2(u, v) / 2.1).g * .6);
    float paint = cob ? 0. : max(paintW, paintY) * wear;
    vec3 pc = paintY > paintW ? vec3(.8, .56, .1) : vec3(.82, .82, .78);
    alb = mix(alb, pc * (.85 + .15 * gB.a), paint);
    wRough = mix(wRough, .5, paint); wN = normalize(mix(wN, vec3(0., 0., 1.), paint * .7));
  }

  // ---- wetness and puddles (rain)
  if (uWet > .001) {
    float wetH = uWet * hor;
    alb *= mix(1., .58, wetH);
    wRough = mix(wRough, wRough * .35, wetH);
    float pm = gB.g * .55 + (1. - hgt) * .3 + puddleBias + texture2D(uGrime, cWP.xz / 31.).g * .3;
    float puddle = smoothstep(.9 - uWet * .42, .94 - uWet * .42, pm) * hor * step(hL, .5);
    alb *= mix(1., .35, puddle); wRough = mix(wRough, .02, puddle); wN = normalize(mix(wN, vec3(0., 0., 1.), puddle)); wAO = mix(wAO, 1., puddle);
    float wetV = uWet * vert * (.35 + .65 * gS.r); alb *= mix(1., .75, wetV); wRough = mix(wRough, wRough * .6, wetV);
  }

  // ---- procedural windows for LOD and debris facades (cFacade.w > 0), pre-filtered:
  // edges are anti-aliased over one pixel footprint, and when the window grid approaches pixel size the
  // pattern fades into its average (frequency clamping) instead of producing moire.
  vec2 fwF = fwidth(fuv); float pxm = max(max(fwF.x, fwF.y), 1e-4); // metres per pixel (uniform control flow)
  if (cFacade.w > .5 && vert > .9) {
    vec2 cuv, cid, ws; float edge;
    facadeWindow(fuv, cFacade, cuv, cid, ws, edge);
    float rowH = cid.y < .5 ? cFacade.z : cFacade.y;
    float farF = smoothstep(.1, .35, pxm / min(cFacade.x, rowH));
    float cov = mix(smoothstep(-pxm, pxm, edge), ws.x * ws.y / (cFacade.x * rowH), farF);
    float frameK = mix(1. - smoothstep(.06 - pxm, .06 + pxm, edge), .22, farF);
    vec3 T = normalize(cross(vec3(0., 1., 0.), N)), V = normalize(cameraPosition - cWP);
    vec3 vT = vec3(dot(V, T), V.y, dot(V, N));
    float mirror = cFacade.w > 2.5 ? .55 : 0.;
    vec2 gUv = mix(clamp(cuv, 0., 1.), vec2(.5), farF); vec3 gE = (cid.y < .5 && ws.x > 1.4 ? shopRoom(gUv, vT, floor(9. * hh(cid.x, cSeed)), hh(cSeed, cid.x + 3.), ws, uNight, .8) : interiorRoom(gUv, vT, h31(vec3(cid, cSeed)), ws, uNight, 0.)) * (1. - mirror * .8);
    vec3 gA = mix(mix(vec3(.02), vec3(.1, .16, .22), mirror), vec3(.05), frameK);
    float gR = mix(.07, .45, frameK), gM = mix(mirror * .85, .6, frameK);
    float rv = (1. - farF) * (1. - clamp(-edge / .14, 0., 1.)) * (1. - cov); // reveal shadow around the opening
    alb *= mix(1., .55, rv); wAO *= mix(1., .7, rv);
    alb = mix(alb, gA, cov); wRough = mix(wRough, gR, cov); wMetal = mix(wMetal, gM, cov);
    wN = normalize(mix(wN, vec3(0., 0., 1.), cov)); wAO = mix(wAO, 1., cov);
    wEmis = gE * cov * (1. - frameK);
  }
  // specular anti-aliasing: normal-map variance across the pixel raises roughness (no sparkle at distance)
  { vec3 dn = fwidth(wN); wRough = sqrt(clamp(wRough * wRough + min(dot(dn, dn) * 2., .25), 0., 1.)); }
  diffuseColor.rgb *= alb;
}
`;

function dummyNormal() {
  const t = new THREE.DataTexture(new Uint8Array([128, 128, 255, 255]), 1, 1);
  t.needsUpdate = true; return t;
}

export class CityMaterials {
  constructor(lib, lighting) {
    this.lib = lib; this.lighting = lighting;
    this.u = {
      uAlb: { value: null }, uNrm: { value: null }, uGrime: { value: null },
      uTile: { value: pad32((d) => d.meters) }, uMetal: { value: pad32((d) => d.metal) }, uAnti: { value: pad32((d) => d.anti) },
      uWeather: { value: 0.5 }, uDay: { value: 0.6 }, uNormalStr: { value: 1.0 }, uNight: lighting.uniforms.uNight, uWet: { value: 0 }, uDetail: { value: 1 },
      uTaaFrame: { value: 0 }, uPom: { value: pad32((d) => d.pom || 0) }, uPomOn: { value: 1 }, uLodDist: { value: 320 }, uLodBand: { value: 40 },
    };
    lib.onChange((l) => { this.u.uAlb.value = l.alb; this.u.uNrm.value = l.nrm; this.u.uGrime.value = l.grime; });
    this.world = this._world();
    this.worldDetail = this._world('LOD_DETAIL');   // LOD0 chunks
    this.worldFadeOut = this._world('LOD_FADEOUT'); // LOD1 chunks whose LOD0 is ready
    this.glass = this._glass();
  }

  _world(define) {
    const m = new THREE.MeshStandardMaterial({ color: 0xffffff, roughness: 1, metalness: 0, normalMap: CityMaterials._dn || (CityMaterials._dn = dummyNormal()), envMapIntensity: 0.55 });
    if (define) m.defines = { [define]: '' };
    m.onBeforeCompile = (s) => {
      Object.assign(s.uniforms, this.u);
      s.vertexShader = s.vertexShader.replace('#include <common>', '#include <common>\n' + VERT_DECL)
        .replace('#include <begin_vertex>', '#include <begin_vertex>\n' + VERT_BODY);
      s.fragmentShader = s.fragmentShader.replace('#include <common>', '#include <common>\n' + FRAG_DECL)
        .replace('#include <map_fragment>', FRAG_SURFACE)
        .replace('#include <roughnessmap_fragment>', 'float roughnessFactor = wRough;')
        .replace('#include <metalnessmap_fragment>', 'float metalnessFactor = wMetal;')
        .replace('#include <normal_fragment_maps>', 'normal = normalize(tbn * wN);')
        .replace('#include <emissivemap_fragment>', 'totalEmissiveRadiance += wEmis;')
        .replace('#include <aomap_fragment>', `reflectedLight.indirectDiffuse *= wAO; reflectedLight.indirectSpecular *= mix(1., wAO, .7);
          reflectedLight.directDiffuse *= mix(1., wAO, .35);`);
      this.lighting.injectSAO(s);
    };
    m.customProgramCacheKey = () => 'city-world-v3' + (define || '');
    return m;
  }

  // window panes of detailed buildings: reflective glass with interior mapping
  // attributes: uv = 0..1 on the pane, aFacade = (bayIndex, floorIndex, width, height), aSeed, aLayer = mirror amount, aTint = glass tint
  _glass() {
    const m = new THREE.MeshStandardMaterial({ color: 0xffffff, roughness: 0.04, metalness: 0, envMapIntensity: 0.9 });
    m.onBeforeCompile = (s) => {
      Object.assign(s.uniforms, this.u);
      s.vertexShader = s.vertexShader.replace('#include <common>', '#include <common>\n' + VERT_DECL)
        .replace('#include <begin_vertex>', '#include <begin_vertex>\n' + VERT_BODY);
      s.fragmentShader = s.fragmentShader.replace('#include <common>', '#include <common>\n' + FRAG_DECL)
        .replace('#include <map_fragment>', `float gMirror = cLayer; vec3 gEmis = vec3(0.); float gSign = cFacade.x < -1.5 ? 2. : cFacade.x < -.5 ? 1. : 0.;
          if (gSign < .5) {
            vec3 N = normalize(cWN), T = normalize(cross(vec3(0., 1., 0.), N)), V = normalize(cameraPosition - cWP);
            vec3 vT = vec3(dot(V, T), V.y, dot(V, N)); float shop = cSeed < 0. ? 1. : 0.; float aS = abs(cSeed);
            if (cSeed < 0.) gEmis = shopRoom(cUv, vT, floor(aS + .001) - 1., fract(aS + .001), cFacade.zw, uNight, 1.);
            else if (cFacade.y < .5 && cFacade.z > 1.4) gEmis = shopRoom(cUv, vT, floor(9. * hh(cFacade.x, aS)), hh(aS, cFacade.x + 3.), cFacade.zw, uNight, .8);
            else gEmis = interiorRoom(cUv, vT, h31(vec3(cFacade.xy, aS)), cFacade.zw, uNight, shop);
            gEmis *= (1. - gMirror * .8);
            vec2 e = min(cUv, 1. - cUv) * cFacade.zw; gEmis *= smoothstep(0., .06, min(e.x, e.y)) * .6 + .4;
            diffuseColor.rgb = mix(vec3(.015, .018, .02), cTint * .28, gMirror);
          } else if (gSign < 1.5) { // fascia sign: coloured board, bordered, with pseudo lettering that glows at night
            vec2 sz = cFacade.zw, m = cUv * sz; float bd = min(min(m.x, sz.x - m.x), min(m.y, sz.y - m.y));
            float cols = floor(sz.x / .2), cx = floor(cUv.x * cols), cell = fract(cUv.x * cols), cy = (cUv.y - .5) / .3;
            float bar = step(.3, h21(vec2(cx, abs(cSeed))) ) * step(abs(cy), 1.) * step(.14, cell) * step(cell, .86) * step(.05, cUv.x) * step(cUv.x, .95);
            float gap = step(.18, h21(vec2(floor(cx * .5), abs(cSeed) + 3.)));
            float ink = bar * gap * (.55 + .45 * h21(vec2(cx, cy > 0. ? 1. : 2.)));
            float border = 1. - smoothstep(.05, .08, bd);
            diffuseColor.rgb = cTint * (.42 + .25 * border);
            vec3 inkCol = mix(vec3(1.), cTint * 1.6 + .25, .35);
            gEmis = inkCol * ink * (.12 + uNight * 2.4) + cTint * border * uNight * .5;
            diffuseColor.rgb = mix(diffuseColor.rgb, inkCol * .85, ink * (1. - uNight * .5));
          } else { // small neon 'open' sign
            vec2 q = cUv - .5; float ring = smoothstep(.07, .0, abs(max(abs(q.x * 1.3) - .3, abs(q.y) - .2)));
            float txt = step(.5, h21(floor(vec2(cUv.x * 7., cUv.y * 3.)))) * step(abs(q.y), .1) * step(abs(q.x), .33);
            gEmis = cTint * (ring + txt * .6) * (.5 + uNight * 5.); diffuseColor.rgb = vec3(.02);
          }`)
        .replace('#include <roughnessmap_fragment>', 'float roughnessFactor = gSign > .5 ? .5 : roughness;')
        .replace('#include <metalnessmap_fragment>', 'float metalnessFactor = gSign > .5 ? 0. : gMirror * .85;')
        .replace('#include <emissivemap_fragment>', 'totalEmissiveRadiance += gEmis;');
      this.lighting.injectSAO(s);
    };
    m.customProgramCacheKey = () => 'city-glass-v4';
    return m;
  }
}
