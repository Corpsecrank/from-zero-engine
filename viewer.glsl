/* Every shader of the scene viewer. Each program compiles this file with one
   stage name defined (SCENE_VERTEX, LIGHTING_FRAGMENT, ...). Techniques, with
   the published work they follow:
     shading      Karis, "Real Shading in Unreal Engine 4" (SIGGRAPH 2013)
     sky          single-scattering atmosphere after Nishita et al. 1993 and
                  Bruneton & Neyret 2008, constants from Hillaire 2020
     ambient occl. McGuire et al., "Scalable Ambient Obscurance" (HPG 2012)
     multi-bounce AO  Jimenez et al., "Practical Real-Time Strategies for
                  Accurate Indirect Occlusion" (2016)
     anti-aliasing Karis, "High Quality Temporal Supersampling" (SIGGRAPH 2014)
     bloom        Jimenez, "Next Generation Post Processing in Call of Duty:
                  Advanced Warfare" (SIGGRAPH 2014)
     tone mapping ACES, as fitted by Stephen Hill
     normal maps  Schüler, "Normal Mapping without Precomputed Tangents" (2013) */

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 view_projection;            /* this frame, jittered for anti-aliasing */
    mat4 inverse_view_projection;
    mat4 previous_view_projection;   /* last frame, without jitter */
    mat4 shadow_matrix;              /* world to shadow-map texture coordinates and depth */
    vec4 camera;                     /* position; w: seconds */
    vec4 sun;                        /* unit vector toward the sun */
    vec4 resolution;                 /* width, height, 1 / width, 1 / height */
    uvec4 options;                   /* x: feature switches, y: frame number, z: debug view */
};

const float PI = 3.14159265;
const uint SHADOWS = 1u, AMBIENT_OCCLUSION = 2u, INDIRECT = 4u, BLOOM = 8u, ANTI_ALIASING = 16u, FOG = 32u;
bool enabled(uint feature) { return (options.x & feature) != 0u; }

/* A per-pixel noise value in 0..1 that changes every frame; anti-aliasing averages it away. */
float pixel_noise(vec2 pixel) {
    pixel += 5.588238 * float(options.y % 64u);
    return fract(52.9829189 * fract(dot(pixel, vec2(0.06711056, 0.00583715))));
}

vec3 world_from_depth(vec2 uv, float depth) {
    vec4 p = inverse_view_projection * vec4(uv * 2.0 - 1.0, depth * 2.0 - 1.0, 1.0);
    return p.xyz / p.w;
}

/* ---------------------------------------------------------------- atmosphere */

const float EARTH_RADIUS = 6360e3, ATMOSPHERE_RADIUS = 6460e3;
const vec3 RAYLEIGH_SCATTERING = vec3(5.802e-6, 13.558e-6, 33.1e-6);
const float MIE_SCATTERING = 3.996e-6, MIE_EXTINCTION = 4.440e-6;
const vec3 OZONE_ABSORPTION = vec3(0.650e-6, 1.881e-6, 0.085e-6);
const vec3 SUN_IRRADIANCE = vec3(20.0);   /* arbitrary scale: exposure sets the final brightness */
const vec3 VIEWER = vec3(0.0, EARTH_RADIUS + 100.0, 0.0);

float sphere_exit(vec3 origin, vec3 direction, float radius) {   /* origin is inside the sphere */
    float b = dot(origin, direction), c = dot(origin, origin) - radius * radius;
    return -b + sqrt(max(b * b - c, 0.0));
}

float ground_hit(vec3 origin, vec3 direction) {   /* distance to the planet's surface, or -1 */
    float b = dot(origin, direction), c = dot(origin, origin) - EARTH_RADIUS * EARTH_RADIUS, d = b * b - c;
    return d < 0.0 || b > 0.0 ? -1.0 : -b - sqrt(d);
}

vec3 air_density(vec3 p) {   /* Rayleigh, Mie and ozone, relative to sea level */
    float height = max(length(p) - EARTH_RADIUS, 0.0);
    return vec3(exp(-height / 8000.0), exp(-height / 1200.0), max(0.0, 1.0 - abs(height - 25000.0) / 15000.0));
}

vec3 extinction(vec3 optical_depth) {
    return RAYLEIGH_SCATTERING * optical_depth.x + MIE_EXTINCTION * optical_depth.y + OZONE_ABSORPTION * optical_depth.z;
}

vec3 sun_transmittance(vec3 p, vec3 toward_sun) {
    if (ground_hit(p, toward_sun) > 0.0) return vec3(0.0);
    float step_length = sphere_exit(p, toward_sun, ATMOSPHERE_RADIUS) / 12.0;
    vec3 depth = vec3(0.0);
    for (int i = 0; i < 12; i++) depth += air_density(p + toward_sun * ((float(i) + 0.5) * step_length));
    return exp(-extinction(depth * step_length));
}

vec3 sunlight() { return SUN_IRRADIANCE * sun_transmittance(VIEWER, sun.xyz); }

vec3 sky_radiance(vec3 direction) {
    float ground = ground_hit(VIEWER, direction);
    float step_length = (ground > 0.0 ? ground : sphere_exit(VIEWER, direction, ATMOSPHERE_RADIUS)) / 32.0;
    vec3 depth = vec3(0.0), rayleigh = vec3(0.0), mie = vec3(0.0);
    for (int i = 0; i < 32; i++) {
        vec3 p = VIEWER + direction * ((float(i) + 0.5) * step_length);
        vec3 density = air_density(p) * step_length;
        depth += density;
        vec3 light = exp(-extinction(depth)) * sun_transmittance(p, sun.xyz);
        rayleigh += density.x * light;
        mie += density.y * light;
    }
    float mu = dot(direction, sun.xyz), g = 0.8;
    float rayleigh_phase = 3.0 / (16.0 * PI) * (1.0 + mu * mu);
    float mie_phase = 3.0 / (8.0 * PI) * (1.0 - g * g) * (1.0 + mu * mu) / ((2.0 + g * g) * pow(1.0 + g * g - 2.0 * g * mu, 1.5));
    vec3 radiance = SUN_IRRADIANCE * (rayleigh * RAYLEIGH_SCATTERING * rayleigh_phase + mie * MIE_SCATTERING * mie_phase);
    if (ground > 0.0) {   /* the land far below, lit by the sun, seen through the air */
        vec3 p = VIEWER + direction * ground;
        radiance += exp(-extinction(depth)) * SUN_IRRADIANCE * sun_transmittance(p, sun.xyz)
                  * max(dot(normalize(p), sun.xyz), 0.0) * 0.3 / PI;
    }
    return radiance;
}

/* Direction through a cube-map face texel, following OpenGL's face orientation table. */
vec3 cube_direction(int face, vec2 uv) {
    vec2 st = uv * 2.0 - 1.0;
    vec3 d = face == 0 ? vec3(1.0, -st.y, -st.x) : face == 1 ? vec3(-1.0, -st.y, st.x)
           : face == 2 ? vec3(st.x, 1.0, st.y)   : face == 3 ? vec3(st.x, -1.0, -st.y)
           : face == 4 ? vec3(st.x, -st.y, 1.0)  : vec3(-st.x, -st.y, -1.0);
    return normalize(d);
}

/* ---------------------------------------------------------------- shading model */

float ggx_distribution(float a2, float nh) {
    float d = (nh * a2 - nh) * nh + 1.0;
    return a2 / (PI * d * d);
}

float smith_visibility(float a, float nv, float nl) {   /* Smith joint, approximated */
    float v = nl * (nv * (1.0 - a) + a), l = nv * (nl * (1.0 - a) + a);
    return 0.5 / (v + l + 1e-5);
}

vec3 fresnel(vec3 f0, float vh) {
    float fc = pow(1.0 - vh, 5.0);
    return clamp(50.0 * f0.g, 0.0, 1.0) * fc + (1.0 - fc) * f0;
}

/* The split-sum environment term's scale and bias, as a closed-form fit (Karis 2014, after Lazarov). */
vec3 environment_brdf(vec3 f0, float roughness, float nv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022), c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * nv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

/* ================================================================ stages */

#ifdef SCENE_VERTEX
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texcoord;
layout(location = 0) uniform mat4 transform;
out vec3 world_position;
out vec3 world_normal;
out vec2 uv;
void main() {
    world_position = position;
    world_normal = normal;
    uv = texcoord;
    gl_Position = transform * vec4(position, 1.0);
}
#endif

#ifdef FULLSCREEN_VERTEX
out vec2 uv;
void main() {   /* one triangle that covers the screen */
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
#endif

#if defined(GBUFFER_FRAGMENT) || defined(SHADOW_FRAGMENT)
layout(binding = 0) uniform sampler2D base_color_map;
layout(location = 1) uniform vec4 base_color_factor;
layout(location = 2) uniform vec3 material;   /* metallic, roughness, alpha cutoff (0: opaque) */
in vec3 world_position;
in vec3 world_normal;
in vec2 uv;
#endif

#ifdef SHADOW_FRAGMENT
void main() {
    if (material.z > 0.0 && texture(base_color_map, uv).a * base_color_factor.a < material.z) discard;
}
#endif

#ifdef GBUFFER_FRAGMENT
layout(binding = 1) uniform sampler2D normal_map;
layout(binding = 2) uniform sampler2D metallic_roughness_map;
layout(location = 0) out vec4 out_albedo_metallic;
layout(location = 1) out vec4 out_normal_roughness;

mat3 cotangent_frame(vec3 n, vec3 p, vec2 texcoord) {
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    vec2 duv1 = dFdx(texcoord), duv2 = dFdy(texcoord);
    vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x, b = dp2perp * duv1.y + dp1perp * duv2.y;
    float scale = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return mat3(t * scale, -b * scale, n);   /* glTF's v runs down the image, its green channel up */
}

void main() {
    vec3 n = normalize(world_normal);
    if (!gl_FrontFacing) n = -n;
    mat3 frame = cotangent_frame(n, world_position, uv);
    vec4 base = texture(base_color_map, uv) * base_color_factor;
    if (base.a < material.z) discard;
    vec3 tangent_normal = texture(normal_map, uv).xyz * 2.0 - 1.0;
    n = normalize(frame * tangent_normal);
    vec2 metallic_roughness = texture(metallic_roughness_map, uv).bg * material.xy;
    out_albedo_metallic = vec4(base.rgb, metallic_roughness.x);
    out_normal_roughness = vec4(n, max(metallic_roughness.y, 0.04));
}
#endif

#ifdef SKY_FRAGMENT
layout(location = 0) uniform int face;
in vec2 uv;
out vec4 color;
void main() { color = vec4(sky_radiance(cube_direction(face, uv)), 1.0); }
#endif

#ifdef SPECULAR_FILTER_FRAGMENT
layout(binding = 0) uniform samplerCube sky;
layout(location = 0) uniform int face;
layout(location = 1) uniform float roughness;
in vec2 uv;
out vec4 color;
void main() {
    vec3 n = cube_direction(face, uv);
    vec3 up = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t = normalize(cross(up, n)), b = cross(n, t);
    float a = roughness * roughness, a2 = a * a, texel_angle = 4.0 * PI / (6.0 * 128.0 * 128.0);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    const uint COUNT = 128u;
    for (uint i = 0u; i < COUNT; i++) {   /* GGX importance sampling, assuming view = normal */
        vec2 xi = vec2(float(i) / float(COUNT), float(bitfieldReverse(i)) * 2.3283064e-10);
        float phi = 2.0 * PI * xi.x, cos_theta = sqrt((1.0 - xi.y) / (1.0 + (a2 - 1.0) * xi.y));
        float sin_theta = sqrt(1.0 - cos_theta * cos_theta);
        vec3 h = t * (sin_theta * cos(phi)) + b * (sin_theta * sin(phi)) + n * cos_theta;
        vec3 l = 2.0 * dot(n, h) * h - n;
        float nl = dot(n, l);
        if (nl <= 0.0) continue;
        /* read a blurrier level where samples are sparse, so few samples are enough */
        float pdf = ggx_distribution(a2, cos_theta) / 4.0;
        float level = 0.5 * log2(1.0 / (float(COUNT) * pdf * texel_angle)) + 1.0;
        sum += textureLod(sky, l, max(level, 0.0)).rgb * nl;
        weight += nl;
    }
    color = vec4(sum / weight, 1.0);
}
#endif

#ifdef AMBIENT_OCCLUSION_FRAGMENT
layout(binding = 0) uniform sampler2D depth_map;
layout(binding = 1) uniform sampler2D normal_roughness_map;
in vec2 uv;
out float occlusion;
void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(depth_map, pixel, 0).r;
    if (depth == 1.0 || !enabled(AMBIENT_OCCLUSION)) {
        occlusion = 1.0;
        return;
    }
    vec3 p = world_from_depth(uv, depth), n = texelFetch(normal_roughness_map, pixel, 0).xyz;
    vec3 up = abs(n.y) < 0.999 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0);
    vec3 t = normalize(cross(up, n)), b = cross(n, t);
    const float RADIUS = 0.6, BIAS = 0.01;
    const int COUNT = 12;
    float noise = pixel_noise(gl_FragCoord.xy), sum = 0.0;
    for (int i = 0; i < COUNT; i++) {   /* a spiral of points on the surface's tangent disc */
        float fraction = (float(i) + noise) / float(COUNT), angle = float(i) * 2.39996 + noise * 2.0 * PI;
        vec3 target = p + (t * cos(angle) + b * sin(angle)) * (RADIUS * fraction) + n * 0.02;
        vec4 clip = view_projection * vec4(target, 1.0);
        vec2 sample_uv = clip.xy / clip.w * 0.5 + 0.5;
        if (any(lessThan(sample_uv, vec2(0.0))) || any(greaterThan(sample_uv, vec2(1.0)))) continue;
        vec3 v = world_from_depth(sample_uv, textureLod(depth_map, sample_uv, 0.0).r) - p;
        float vv = dot(v, v), falloff = max(RADIUS * RADIUS - vv, 0.0);
        sum += falloff * falloff * falloff * max((dot(v, n) - BIAS) / (vv + 0.01), 0.0);
    }
    occlusion = max(0.0, 1.0 - sum * 5.0 / (pow(RADIUS, 6.0) * float(COUNT)));
}
#endif

#ifdef LIGHTING_FRAGMENT
layout(binding = 0) uniform sampler2D albedo_metallic_map;
layout(binding = 1) uniform sampler2D normal_roughness_map;
layout(binding = 2) uniform sampler2D depth_map;
layout(binding = 3) uniform sampler2D occlusion_map;
layout(binding = 4) uniform samplerCube sky_specular;
layout(binding = 5) uniform sampler2DShadow shadow_map;
in vec2 uv;
out vec4 color;

const float SPECULAR_LEVELS = 6.0;

float sun_shadow(vec3 p, vec3 n) {
    if (!enabled(SHADOWS)) return 1.0;
    vec4 s = shadow_matrix * vec4(p + n * 0.03, 1.0);   /* pushed off the surface against self-shadowing */
    float angle = pixel_noise(gl_FragCoord.xy) * 2.0 * PI, lit = 0.0;
    const int COUNT = 12;
    for (int i = 0; i < COUNT; i++) {   /* a rotated spiral of filtered depth comparisons */
        float radius = sqrt((float(i) + 0.5) / float(COUNT)) * 2.5 / 4096.0, a = float(i) * 2.39996 + angle;
        lit += texture(shadow_map, vec3(s.xy + radius * vec2(cos(a), sin(a)), s.z - 0.0002));
    }
    return lit / float(COUNT);
}

vec3 multi_bounce(float visibility, vec3 albedo) {   /* light bounced inside creases makes them less dark */
    vec3 a = 2.0404 * albedo - 0.3324, b = -4.7951 * albedo + 0.6417, c = 2.7552 * albedo + 0.6903;
    return max(vec3(visibility), ((visibility * a + b) * visibility + c) * visibility);
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    float depth = texelFetch(depth_map, pixel, 0).r;
    vec3 p = world_from_depth(uv, depth), view = normalize(camera.xyz - p);
    vec3 sun_light = sunlight();
    if (depth == 1.0) {   /* sky, with the sun's disc */
        vec3 direction = -view, sky = textureLod(sky_specular, direction, 0.0).rgb;
        float disc = smoothstep(0.99996, 0.99998, dot(direction, sun.xyz));
        color = vec4(sky + min(sun_light * disc * 2000.0, vec3(30000.0)), 1.0);
        return;
    }
    vec4 albedo_metallic = texelFetch(albedo_metallic_map, pixel, 0);
    vec4 normal_roughness = texelFetch(normal_roughness_map, pixel, 0);
    vec3 albedo = albedo_metallic.rgb, n = normalize(normal_roughness.xyz);
    float metallic = albedo_metallic.a, roughness = normal_roughness.a;
    vec3 diffuse_color = albedo * (1.0 - metallic), f0 = mix(vec3(0.04), albedo, metallic);
    float nv = max(dot(n, view), 1e-4), a = roughness * roughness;

    vec3 l = sun.xyz, h = normalize(view + l);
    float nl = max(dot(n, l), 0.0), nh = max(dot(n, h), 0.0), vh = max(dot(view, h), 0.0);
    vec3 specular = ggx_distribution(a * a, nh) * smith_visibility(a, nv, nl) * fresnel(f0, vh);
    vec3 direct = (diffuse_color / PI + specular) * sun_light * nl * (nl > 0.0 ? sun_shadow(p, n) : 0.0);

    float visibility = texelFetch(occlusion_map, pixel, 0).r;
    vec3 irradiance = textureLod(sky_specular, n, SPECULAR_LEVELS - 1.0).rgb * PI;
    vec3 ambient = diffuse_color / PI * irradiance * multi_bounce(visibility, diffuse_color);
    vec3 reflected = textureLod(sky_specular, reflect(-view, n), roughness * (SPECULAR_LEVELS - 1.0)).rgb;
    float specular_occlusion = clamp(pow(nv + visibility, exp2(-16.0 * a - 1.0)) - 1.0 + visibility, 0.0, 1.0);
    ambient += reflected * environment_brdf(f0, roughness, nv) * specular_occlusion;
    color = vec4(direct + ambient, 1.0);
}
#endif

#ifdef ANTI_ALIASING_FRAGMENT
layout(binding = 0) uniform sampler2D current_map;
layout(binding = 1) uniform sampler2D history_map;
layout(binding = 2) uniform sampler2D depth_map;
layout(location = 0) uniform int history_valid;
in vec2 uv;
out vec4 color;

vec3 to_ycocg(vec3 c) { return vec3(c.r * 0.25 + c.g * 0.5 + c.b * 0.25, c.r * 0.5 - c.b * 0.5, -c.r * 0.25 + c.g * 0.5 - c.b * 0.25); }
vec3 from_ycocg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }
/* Blending in a compressed range stops single bright pixels from dominating (Karis 2014). */
vec3 compress(vec3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }
vec3 expand(vec3 c) { return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4); }

vec3 history_sample(vec2 at) {   /* Catmull-Rom filtering in five bilinear reads keeps the history sharp */
    vec2 position = at * resolution.xy, center = floor(position - 0.5) + 0.5, f = position - center;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
    vec2 p0 = (center - 1.0) * resolution.zw, p3 = (center + 2.0) * resolution.zw;
    vec2 p12 = (center + w2 / w12) * resolution.zw;
    vec3 sum = texture(history_map, vec2(p12.x, p0.y)).rgb * (w12.x * w0.y)
             + texture(history_map, vec2(p0.x, p12.y)).rgb * (w0.x * w12.y)
             + texture(history_map, p12).rgb * (w12.x * w12.y)
             + texture(history_map, vec2(p3.x, p12.y)).rgb * (w3.x * w12.y)
             + texture(history_map, vec2(p12.x, p3.y)).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / weight, vec3(0.0));
}

void main() {
    ivec2 pixel = ivec2(gl_FragCoord.xy);
    vec3 current = texelFetch(current_map, pixel, 0).rgb;
    if (!enabled(ANTI_ALIASING) || history_valid == 0) {
        color = vec4(current, 1.0);
        return;
    }
    float closest = 1.0;   /* follow the nearest surface around the pixel, so edges move with their object */
    ivec2 closest_pixel = pixel;
    vec3 mean = vec3(0.0), square = vec3(0.0);
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            ivec2 neighbour = clamp(pixel + ivec2(x, y), ivec2(0), ivec2(resolution.xy) - 1);
            float d = texelFetch(depth_map, neighbour, 0).r;
            if (d < closest) closest = d, closest_pixel = neighbour;
            vec3 c = to_ycocg(compress(texelFetch(current_map, neighbour, 0).rgb));
            mean += c;
            square += c * c;
        }
    vec2 closest_uv = (vec2(closest_pixel) + 0.5) * resolution.zw;
    vec4 previous = previous_view_projection * vec4(world_from_depth(closest_uv, closest), 1.0);
    vec2 history_uv = uv - (closest_uv - (previous.xy / previous.w * 0.5 + 0.5));

    mean /= 9.0;
    vec3 deviation = sqrt(max(square / 9.0 - mean * mean, 0.0)) * 1.25;
    vec3 history = to_ycocg(compress(history_sample(history_uv)));
    vec3 offset = history - mean, extent = max(deviation, 1e-5);   /* clip the history toward the neighbourhood's colour range */
    float distance_out = max(abs(offset.x) / extent.x, max(abs(offset.y) / extent.y, abs(offset.z) / extent.z));
    if (distance_out > 1.0) history = mean + offset / distance_out;

    float keep = any(lessThan(history_uv, vec2(0.0))) || any(greaterThan(history_uv, vec2(1.0))) ? 0.0 : 0.9;
    vec3 result = mix(to_ycocg(compress(current)), history, keep);
    color = vec4(expand(from_ycocg(result)), 1.0);
}
#endif

#ifdef BLOOM_DOWN_FRAGMENT
layout(binding = 0) uniform sampler2D source;
layout(location = 0) uniform int first_level;
in vec2 uv;
out vec4 color;

vec3 tap(float x, float y) { return texture(source, uv + vec2(x, y) * 1.0 / vec2(textureSize(source, 0))).rgb; }

vec3 box_average(vec3 a, vec3 b, vec3 c, vec3 d) {   /* the first level weights by brightness, taming single hot pixels */
    if (first_level == 0) return (a + b + c + d) * 0.25;
    vec4 w = 1.0 / (1.0 + vec4(dot(a, vec3(0.2126, 0.7152, 0.0722)), dot(b, vec3(0.2126, 0.7152, 0.0722)),
                               dot(c, vec3(0.2126, 0.7152, 0.0722)), dot(d, vec3(0.2126, 0.7152, 0.0722))));
    return (a * w.x + b * w.y + c * w.z + d * w.w) / (w.x + w.y + w.z + w.w);
}

void main() {   /* 13 taps as five overlapping boxes */
    vec3 a = tap(-2.0, -2.0), b = tap(0.0, -2.0), c = tap(2.0, -2.0), d = tap(-1.0, -1.0), e = tap(1.0, -1.0);
    vec3 f = tap(-2.0, 0.0), g = tap(0.0, 0.0), h = tap(2.0, 0.0), i = tap(-1.0, 1.0), j = tap(1.0, 1.0);
    vec3 k = tap(-2.0, 2.0), l = tap(0.0, 2.0), m = tap(2.0, 2.0);
    vec3 result = box_average(d, e, i, j) * 0.5 + (box_average(a, b, f, g) + box_average(b, c, g, h)
                + box_average(f, g, k, l) + box_average(g, h, l, m)) * 0.125;
    color = vec4(min(result, vec3(60000.0)), 1.0);
}
#endif

#ifdef BLOOM_UP_FRAGMENT
layout(binding = 0) uniform sampler2D source;
in vec2 uv;
out vec4 color;
void main() {   /* 3x3 tent, added onto the larger level by blending */
    vec2 t = 1.0 / vec2(textureSize(source, 0));
    vec3 sum = texture(source, uv).rgb * 4.0;
    sum += (texture(source, uv + vec2(-t.x, 0.0)).rgb + texture(source, uv + vec2(t.x, 0.0)).rgb
          + texture(source, uv + vec2(0.0, -t.y)).rgb + texture(source, uv + vec2(0.0, t.y)).rgb) * 2.0;
    sum += texture(source, uv - t).rgb + texture(source, uv + t).rgb
         + texture(source, uv + vec2(t.x, -t.y)).rgb + texture(source, uv + vec2(-t.x, t.y)).rgb;
    color = vec4(sum / 16.0, 1.0);
}
#endif

#ifdef EXPOSURE_COMPUTE
layout(local_size_x = 256) in;
layout(binding = 0) uniform sampler2D luminance_source;   /* a small, already blurred level of the bloom chain */
layout(std430, binding = 1) buffer Exposure { float exposure; };
layout(location = 0) uniform float adaptation;            /* 0..1: how far to move toward the target this frame */
shared float sums[256], weights[256];
void main() {
    uint i = gl_LocalInvocationIndex;
    float sum = 0.0, weight = 0.0;
    for (uint k = 0u; k < 16u; k++) {   /* 4096 readings on a 64 x 64 grid, the centre counting most */
        uint index = i * 16u + k;
        vec2 at = (vec2(index % 64u, index / 64u) + 0.5) / 64.0;
        float luminance = dot(textureLod(luminance_source, at, 0.0).rgb, vec3(0.2126, 0.7152, 0.0722));
        float w = 1.0 - 0.75 * min(length(at - 0.5) * 1.6, 1.0);
        sum += log2(max(luminance, 1e-5)) * w;
        weight += w;
    }
    sums[i] = sum;
    weights[i] = weight;
    barrier();
    for (uint stride = 128u; stride > 0u; stride >>= 1) {
        if (i < stride) sums[i] += sums[i + stride], weights[i] += weights[i + stride];
        barrier();
    }
    if (i == 0u) {
        float average = clamp(sums[0] / weights[0], -6.0, 6.0);   /* limits, as a camera's range has */
        float target = log2(0.18) - average;
        exposure = exp2(mix(log2(max(exposure, 1e-6)), target, adaptation));
    }
}
#endif

#ifdef FINAL_FRAGMENT
layout(binding = 0) uniform sampler2D scene_map;
layout(binding = 1) uniform sampler2D bloom_map;
layout(std430, binding = 1) buffer Exposure { float exposure; };
in vec2 uv;
out vec4 color;

vec3 aces(vec3 c) {   /* ACES reference rendering and output transforms, fitted (Stephen Hill) */
    const mat3 input_matrix = mat3(0.59719, 0.07600, 0.02840, 0.35458, 0.90834, 0.13383, 0.04823, 0.01566, 0.83777);
    const mat3 output_matrix = mat3(1.60475, -0.10208, -0.00327, -0.53108, 1.10813, -0.07276, -0.07367, -0.00605, 1.07602);
    c = input_matrix * c;
    c = (c * (c + 0.0245786) - 0.000090537) / (c * (0.983729 * c + 0.4329510) + 0.238081);
    return clamp(output_matrix * c, 0.0, 1.0);
}

vec3 srgb_encode(vec3 c) { return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c)); }

void main() {
    vec2 at = vec2(uv.x, 1.0 - uv.y);   /* rows come out top first, as the window and PNG files want them */
    vec3 c = texture(scene_map, at).rgb;
    if (enabled(BLOOM)) c = mix(c, texture(bloom_map, at).rgb / 6.0, 0.06);
    c *= exposure;
    vec2 centre = at - 0.5;
    c *= 1.0 - 0.35 * dot(centre, centre) * 2.0;   /* gentle lens vignette */
    c = srgb_encode(aces(c));
    c += (pixel_noise(gl_FragCoord.xy) - 0.5) / 255.0;   /* dither away banding in smooth gradients */
    color = vec4(c, 1.0);
}
#endif
