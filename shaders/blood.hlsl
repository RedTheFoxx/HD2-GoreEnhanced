// Blood on surfaces. The game has already lit, fogged and textured the pixel;
// blood is composited as an optical layer over it:
//   mul pass:  dst * F, where F = transmission + blood reflectance / albedo.
//              dst / albedo is the light the game computed for that very pixel
//              (lightmaps, shadows, lamps), so blood is relit by it exactly.
//   spec pass: adds the reflections of the wet film.
float4x4 viewProj : register(c0);
float4 eye : register(c4);
float4 fog : register(c5);   // mode, start or density, 1/(end-start), end
float4x4 object : register(c8);

float4 pEye : register(c0);
float4 pTex : register(c1);  // blood texture size, 1/size, texel in metres, noise scale
float4 pAlbedo : register(c2); // fallback albedo rgb, 1 = use the game texture
float4 pAmbient : register(c3);
float4 pSky : register(c4);
float4 lightPos[4] : register(c5);   // xyz position or direction, w: 0 directional, else 1/range
float4 lightColor[4] : register(c9);
float4 pMode : register(c13); // intensity, gloss, body, time

sampler2D bloodMap : register(s0);
sampler2D baseMap : register(s1);
sampler2D noiseMap : register(s2);

struct VsOut {
  float4 pos : POSITION;
  float2 uv : TEXCOORD0;
  float2 base : TEXCOORD1;
  float4 world : TEXCOORD2; // w = fog visibility
  float3 normal : TEXCOORD3;
};

float fogOf(float z) {
  if (fog.x < .5) return 1;
  if (fog.x < 1.5) return saturate((fog.w - z) * fog.z);
  if (fog.x < 2.5) return saturate(exp(-z * fog.y));
  float k = z * fog.y;
  return saturate(exp(-k * k));
}

VsOut vsSurface(float3 pos : POSITION, float3 normal : NORMAL, float2 uv : TEXCOORD0,
                float2 base : TEXCOORD1) {
  VsOut o;
  float4 w = mul(float4(pos, 1), object);
  float3 pulled = w.xyz + (eye.xyz - w.xyz) * eye.w; // along the view ray: no shift on screen
  o.pos = mul(float4(pulled, 1), viewProj);
  o.uv = uv;
  o.base = base;
  o.world = float4(w.xyz, fogOf(o.pos.w));
  o.normal = mul(float4(normal, 0), object).xyz;
  return o;
}

// Cubic B-spline in four bilinear taps: 2.5 mm cells become smooth contours.
float4 bloodAt(float2 uv) {
  float2 p = uv * pTex.x - .5, i = floor(p), f = p - i, f2 = f * f, f3 = f2 * f;
  float2 w0 = (1 - f) * (1 - f) * (1 - f) / 6, w1 = (4 - 6 * f2 + 3 * f3) / 6,
         w3 = f3 / 6, w2 = 1 - w0 - w1 - w3;
  float2 a = w0 + w1, b = w2 + w3;
  float2 t0 = (i - .5 + w1 / a) * pTex.y, t1 = (i + 1.5 + w3 / b) * pTex.y;
  float2 dx = ddx(uv), dy = ddy(uv);
  return (tex2Dgrad(bloodMap, float2(t0.x, t0.y), dx, dy) * a.x +
          tex2Dgrad(bloodMap, float2(t1.x, t0.y), dx, dy) * b.x) * a.y +
         (tex2Dgrad(bloodMap, float2(t0.x, t1.y), dx, dy) * a.x +
          tex2Dgrad(bloodMap, float2(t1.x, t1.y), dx, dy) * b.x) * b.y;
}

struct Film {
  float wet, soaked, age, cloth, edge;
};
Film film(float4 b, float4 n, float crevice) {
  Film f;
  f.cloth = b.a;
  f.age = b.b;
  float relief = crevice * lerp(.055, .016, pMode.z) + (n.r - .5) * .026;
  float e = b.r + relief * smoothstep(.015, .14, b.r);
  float fw = clamp(fwidth(e) * 1.1, .008, .035);
  f.edge = smoothstep(.078 - fw, .078 + fw, e);
  f.wet = (b.r * b.r * 4 + .15 * f.edge) * f.edge;
  float g = b.g + (crevice * .022 + (n.g - .5) * lerp(.028, .065, f.cloth)) * saturate(b.g * 10);
  float hard = smoothstep(.022, .055, g), soft = smoothstep(.015, .16, g);
  f.soaked = b.g * b.g * 5 * lerp(hard, soft, f.cloth);
  return f;
}

float4 psMultiply(VsOut i) : COLOR0 {
  float4 b = bloodAt(i.uv);
  clip(b.r + b.g - .012);
  float2 nuv = pMode.z > .5 ? i.uv * pTex.w : i.world.xz * pTex.w + i.world.yy * float2(1.7, .9);
  float4 n = tex2D(noiseMap, nuv);
  float3 albedo = pAlbedo.rgb, around = pAlbedo.rgb;
  if (pAlbedo.w > .5) {
    albedo = pow(abs(tex2D(baseMap, i.base).rgb), 2.2);
    around = pow(abs(tex2Dbias(baseMap, float4(i.base, 0, 3.5)).rgb), 2.2);
  }
  float3 W = float3(.3, .6, .1);
  float lum = dot(albedo, W) + .004, mean = dot(around, W) + .004;
  float crevice = pAlbedo.w > .5 ? clamp((mean - lum) / (mean + .04), -.6, .8) : 0;
  Film f = film(b, n, crevice);
  albedo = max(albedo, .022);
  // Folds, seams and grain of the painted texture stay readable through a soaked
  // surface, and hold a little more blood where they are dark.
  float detail = clamp(lum / mean, .45, 1.7);
  float soakedD = f.soaked * 1.3 * lerp(1.35, .75, saturate(detail * .6)) *
                  lerp(.82 + .36 * n.b, .62 + .76 * n.b, f.cloth);
  float d = (f.wet + soakedD) * pMode.x;
  float soak = saturate(soakedD / (soakedD + f.wet * 2.5 + 1e-4));
  // Whole blood absorbs about 25/mm in green and blue: a 0.05 mm film is already red.
  float3 k = lerp(lerp(float3(8.0, 28, 32), float3(5.5, 16, 18), soak), float3(8.5, 22, 30), f.age);
  // Living skin scatters light back through the film several times: even the thin
  // smear a run leaves behind is a deep red, not a tint.
  float skin = pMode.z * (1 - f.cloth);
  k += skin * float3(4.5, 8, 8) * (1 - .4 * f.age);
  float3 T = exp(-k * d);
  float3 thin = lerp(float3(.056, .0030, .0030), float3(.034, .0088, .0052), f.age);
  thin = lerp(thin, thin * float3(.68, .8, .8), skin);
  float3 thick = lerp(lerp(float3(.038, .0014, .0017), float3(.030, .0038, .0032), soak),
                      float3(.012, .0038, .0026), f.age);
  float3 R = lerp(thin, thick, 1 - exp(-d * 3.0)) * lerp(1, detail, .25 + .75 * soak);
  float3 F = T + (1 - T) * R / albedo;
  // Dried crust is a little uneven and mat.
  F *= 1 - .22 * f.age * f.edge * (n.r - .3);
  F = lerp(1, pow(abs(F), 1 / 2.2), i.world.w);
  return float4(saturate(F * .5), 1);
}

float4 psSpecular(VsOut i) : COLOR0 {
  float4 b = bloodAt(i.uv);
  clip(b.r + b.g * .5 - .03);
  float2 nuv = pMode.z > .5 ? i.uv * pTex.w : i.world.xz * pTex.w + i.world.yy * float2(1.7, .9);
  float4 n = tex2D(noiseMap, nuv);
  float crevice = 0;
  if (pAlbedo.w > .5) {
    float3 W = float3(.3, .6, .1);
    float3 alb = pow(abs(tex2D(baseMap, i.base).rgb), 2.2);
    float3 ard = pow(abs(tex2Dbias(baseMap, float4(i.base, 0, 3.5)).rgb), 2.2);
    float lum = dot(alb, W) + .004, mean = dot(ard, W) + .004;
    crevice = clamp((mean - lum) / (mean + .04), -.6, .8);
  }
  Film f = film(b, n, crevice);
  float fresh = saturate(1 - f.age * 1.15);
  float gloss = f.edge * saturate(f.wet * 9) * fresh +
                .10 * saturate(f.soaked * 3) * fresh * (1 - f.edge);
  clip(gloss - .004);
  // Smooth meniscus normal from the film height.
  float e = pTex.y * 1.35;
  float hx = bloodAt(i.uv + float2(e, 0)).r - bloodAt(i.uv - float2(e, 0)).r,
        hy = bloodAt(i.uv + float2(0, e)).r - bloodAt(i.uv - float2(0, e)).r;
  float2 g = float2(hx, hy) * (8 * max(b.r, .08)) * .5e-3 / (pTex.z * 1.35) * 1.6;
  g += float2(ddx(crevice), ddy(crevice)) * .12 * (1 - saturate(f.wet * 2.5));
  g += (n.ba - .5) * .08 * (1 - f.edge * .6);
  float3 N = normalize(i.normal), dpx = ddx(i.world.xyz), dpy = ddy(i.world.xyz);
  float2 dux = ddx(i.uv), duy = ddy(i.uv);
  float3 c1 = cross(dpy, N), c2 = cross(N, dpx);
  float3 T = c1 * dux.x + c2 * duy.x, B = c1 * dux.y + c2 * duy.y;
  float s = rsqrt(max(dot(T, T), dot(B, B)) + 1e-20);
  float3 V = normalize(pEye.xyz - i.world.xyz);
  N = normalize(N - (T * g.x + B * g.y) * s);
  if (dot(N, V) < 0) N = -N;
  float nv = saturate(dot(N, V));
  float fres = .035 + .75 * pow(1 - nv, 5);
  float3 R = reflect(-V, N);
  float3 env = lerp(pAmbient.rgb * .45, pSky.rgb * 1.25, saturate(R.y * .8 + .35));
  float3 c = env * fres * (.7 + .3 * n.r);
  float power = lerp(24, 190, f.edge);
  for (int k = 0; k < 4; k++) {
    float3 L = lightPos[k].xyz - i.world.xyz * (lightPos[k].w > 0 ? 1 : 0);
    float dist = length(L);
    L /= dist + 1e-5;
    float att = lightPos[k].w > 0 ? saturate(1 - dist * lightPos[k].w) : 1;
    float nh = saturate(dot(N, normalize(L + V)));
    c += lightColor[k].rgb * att * saturate(dot(N, L) * 4) * pow(nh, power) * (.35 + fres) * 1.4;
  }
  return float4(c * gloss * pMode.y * i.world.w, 0);
}

// ---- drops and jets in flight ----------------------------------------------
struct DropOut {
  float4 pos : POSITION;
  float4 color : COLOR0;
  float3 uv : TEXCOORD0; // xy across/along, z = age
  float4 world : TEXCOORD1;
  float3 side : TEXCOORD2;
};
DropOut vsDrop(float3 pos : POSITION, float4 color : COLOR0, float3 uv : TEXCOORD0,
               float3 side : TEXCOORD1) {
  DropOut o;
  o.pos = mul(float4(pos, 1), viewProj);
  o.color = color;
  o.uv = uv;
  o.world = float4(pos, fogOf(o.pos.w));
  o.side = side;
  return o;
}
float4 psDrop(DropOut i) : COLOR0 {
  float r = dot(i.uv.xy, i.uv.xy);
  float w = fwidth(r) + 1e-4;
  float a = saturate((1 - r) / w) * i.color.a;
  clip(a - .01);
  float3 V = normalize(pEye.xyz - i.world.xyz), S = normalize(i.side);
  float3 N = normalize(S * i.uv.x + V * sqrt(saturate(1 - i.uv.x * i.uv.x)) + float3(0, .15, 0));
  float body = sqrt(saturate(1 - r));
  float3 blood = lerp(float3(.56, .035, .030), float3(.30, .014, .014), body);
  float3 c = blood * i.color.rgb;
  float3 R = reflect(-V, N);
  c += pSky.rgb * (.03 + .5 * pow(1 - saturate(dot(N, V)), 4)) * saturate(R.y + .4) * .6;
  for (int k = 0; k < 4; k++) {
    float3 L = lightPos[k].xyz - i.world.xyz * (lightPos[k].w > 0 ? 1 : 0);
    float dist = length(L);
    L /= dist + 1e-5;
    float att = lightPos[k].w > 0 ? saturate(1 - dist * lightPos[k].w) : 1;
    c += lightColor[k].rgb * att * pow(saturate(dot(N, normalize(L + V))), 60) * .55;
  }
  return float4(c, a * i.world.w);
}

float4 psMist(DropOut i) : COLOR0 {
  float r2 = dot(i.uv.xy, i.uv.xy);
  clip(1.0 - r2);
  float t = i.uv.z;
  float seed = i.side.x;
  float dark = i.side.y;
  float2 nuv1 = i.uv.xy * .34 + float2(seed, seed * 1.73) + float2(0, t * .14);
  float2 nuv2 = i.uv.xy * .68 + float2(seed * 2.31 + .37, seed * .89) - float2(t * .09, t * .16);
  float n1 = tex2D(noiseMap, nuv1).r;
  float n2 = tex2D(noiseMap, nuv2).g;
  float wisp = n1 * .62 + n2 * .38;
  float radial = saturate(1.0 - r2);
  radial *= radial;
  float density = radial * saturate((wisp - .14 - t * .24) * 1.9);
  float a = density * i.color.a * i.world.w;
  clip(a - .004);
  float3 mistCol = lerp(float3(.42, .040, .034), float3(.22, .016, .015), saturate(density * 1.4));
  mistCol = lerp(mistCol, mistCol * float3(.68, .75, .75), dark);
  float3 lit = i.color.rgb + pSky.rgb * .18;
  return float4(mistCol * lit, a);
}
