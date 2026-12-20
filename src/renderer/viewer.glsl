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
     volumetric fog Hillaire, "Physically Based and Unified Volumetric Rendering
                  in Frostbite" (SIGGRAPH 2015): its energy-conserving step
     normal maps  Schüler, "Normal Mapping without Precomputed Tangents" (2013)
     indirect light Majercik et al., "Dynamic Diffuse Global Illumination with
                  Ray-Traced Irradiance Fields" (JCGT 2019): probes updated
                  every frame by rays traced through our own BVH */

layout(std140, binding = 0) uniform FrameUniforms {
    mat4 view_projection;            /* this frame, jittered for anti-aliasing */
    mat4 inverse_view_projection;
    mat4 previous_view_projection;   /* last frame, without jitter */
    mat4 shadow_matrix;              /* world to shadow-map texture coordinates and depth */
    vec4 camera;                     /* position; w: seconds */
    vec4 sun;                        /* unit vector toward the sun */
    vec4 resolution;                 /* width, height, 1 / width, 1 / height */
    uvec4 options;                   /* x: feature switches, y: frame number */
    mat4 ray_rotation;               /* random each frame, so probe rays cover every direction over time */
    vec4 probe_grid;                 /* first probe's position; w: spacing */
    uvec4 probe_counts;              /* probes along x, y, z; w: probe tiles per atlas row */
    vec4 light_position[8];          /* local lights; options.z of them are in use */
    vec4 light_color[8];             /* irradiance at 1 m */
};

const float PI = 3.14159265;
const vec3 SPOUT = vec3(-0.5, 1.1, -0.25);   /* top of the plinth add_pool puts in the water */
const float WATER_LEVEL = 0.36;
const float LIGHT_RANGE = 8.0;   /* LIGHT_RANGE in viewer.c: local lights fade to nothing by here */
const uint SPOUT_DROPLETS = 3000u;   /* instances past these are splash; SPOUT_DROPLETS in viewer.c */
const uint SPRAY_SPLASH = 3000u;     /* splash drops; SPRAY_DROPLETS - SPOUT_DROPLETS in viewer.c */
const uint FOAM_BUBBLES = 4000u;     /* drawn after the drops; FOAM_BUBBLES in viewer.c */
const vec2 WAVE_ORIGIN = vec2(-2.48, -0.88), WAVE_SIZE = vec2(3.96, 1.26);   /* the pool's inside, as add_pool builds it */
const ivec2 WAVE_CELLS = ivec2(512, 163);   /* WAVE_WIDTH, WAVE_HEIGHT in viewer.c: about 7.7 mm a cell */
const float WAVE_STEP = 1.0 / 240.0;        /* WAVE_STEP in viewer.c */
const float GRAVITY = 9.81;

uint scramble(uint x) { x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16; return x; }
float random(uint droplet, uint salt) { return float(scramble(droplet * 4u + salt) & 0xFFFFu) / 65535.0; }

/* A spout drop's throw, the same every time round: up and out from the spout until it meets the water. */
void spout_throw(uint droplet, out vec3 velocity0, out float flight) {
    float angle = random(droplet, 0u) * 2.0 * PI;
    float up = mix(2.1, 2.7, random(droplet, 1u)), out_speed = mix(0.3, 0.6, random(droplet, 2u));
    velocity0 = vec3(cos(angle) * out_speed, up, sin(angle) * out_speed);
    flight = (up + sqrt(up * up + 2.0 * GRAVITY * (SPOUT.y - WATER_LEVEL))) / GRAVITY;
}
float since_launch(uint droplet, float flight, float time) { return mod(time + random(droplet, 3u) * flight, flight); }
const uint SHADOWS = 1u, AMBIENT_OCCLUSION = 2u, INDIRECT = 4u, BLOOM = 8u, ANTI_ALIASING = 16u, FOG = 32u, REFLECTIONS = 64u, LENS = 128u;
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

/* ---------------------------------------------------------------- light probes */

const uint PROBE_RAYS = 128u;
const int IRRADIANCE_TILE = 8, DISTANCE_TILE = 16;   /* octahedral maps with a one-texel border */

layout(std430, binding = 5) buffer ProbeStates { float probe_active[]; };   /* 0 for probes stuck inside walls */

vec2 sign_not_zero(vec2 v) { return vec2(v.x >= 0.0 ? 1.0 : -1.0, v.y >= 0.0 ? 1.0 : -1.0); }

vec2 octahedral_encode(vec3 n) {   /* unit vector to -1..1 square */
    vec2 p = n.xy / (abs(n.x) + abs(n.y) + abs(n.z));
    return n.z >= 0.0 ? p : (1.0 - abs(p.yx)) * sign_not_zero(p);
}

vec3 octahedral_decode(vec2 e) {
    vec3 n = vec3(e, 1.0 - abs(e.x) - abs(e.y));
    if (n.z < 0.0) n.xy = (1.0 - abs(n.yx)) * sign_not_zero(n.xy);
    return normalize(n);
}

uint probe_total() { return probe_counts.x * probe_counts.y * probe_counts.z; }
ivec3 probe_cell(uint index) { return ivec3(index % probe_counts.x, (index / probe_counts.x) % probe_counts.y, index / (probe_counts.x * probe_counts.y)); }
uint probe_index(ivec3 cell) { return uint(cell.x) + probe_counts.x * (uint(cell.y) + probe_counts.y * uint(cell.z)); }
vec3 probe_position(ivec3 cell) { return probe_grid.xyz + vec3(cell) * probe_grid.w; }
ivec2 probe_tile(uint index, int tile) { return ivec2(index % probe_counts.w, index / probe_counts.w) * tile; }

vec2 probe_uv(uint index, vec3 direction, int tile, vec2 atlas_size) {
    vec2 inside = (octahedral_encode(direction) * 0.5 + 0.5) * float(tile - 2) + 1.0;
    return (vec2(probe_tile(index, tile)) + inside) / atlas_size;
}

vec3 ray_direction(uint ray) {   /* evenly spread over the sphere (spherical Fibonacci), then turned */
    float z = 1.0 - (2.0 * float(ray) + 1.0) / float(PROBE_RAYS), r = sqrt(max(0.0, 1.0 - z * z));
    float phi = 2.0 * PI * fract(float(ray) * 0.618034);
    return mat3(ray_rotation) * vec3(r * cos(phi), r * sin(phi), z);
}

/* Irradiance at p from the eight surrounding probes, each weighted against light leaking through walls. */
vec3 sample_probes(sampler2D irradiance_atlas, sampler2D distance_atlas, vec3 p, vec3 n, vec3 view) {
    float spacing = probe_grid.w;
    vec3 biased = p + (n * 0.2 + view * 0.8) * (0.3 * spacing);
    ivec3 base = clamp(ivec3(floor((biased - probe_grid.xyz) / spacing)), ivec3(0), ivec3(probe_counts.xyz) - 2);
    vec3 alpha = clamp((biased - probe_position(base)) / spacing, 0.0, 1.0);
    vec2 irradiance_size = vec2(textureSize(irradiance_atlas, 0)), distance_size = vec2(textureSize(distance_atlas, 0));
    vec3 sum = vec3(0.0);
    float total = 0.0;
    for (int i = 0; i < 8; i++) {
        ivec3 offset = ivec3(i & 1, (i >> 1) & 1, i >> 2), cell = base + offset;
        uint index = probe_index(cell);
        vec3 trilinear = mix(1.0 - alpha, alpha, vec3(offset)), to_probe = probe_position(cell) - p;
        float wrap = (dot(to_probe / max(length(to_probe), 1e-4), n) + 1.0) * 0.5;
        float weight = wrap * wrap + 0.2;   /* probes behind the surface count less */
        vec3 from_probe = biased - probe_position(cell);
        float distance = length(from_probe);
        vec2 moments = textureLod(distance_atlas, probe_uv(index, from_probe / max(distance, 1e-4), DISTANCE_TILE, distance_size), 0.0).rg;
        if (distance > moments.x) {   /* Chebyshev: how likely the probe can see this point */
            float variance = abs(moments.y - moments.x * moments.x), d = distance - moments.x;
            float chebyshev = variance / (variance + d * d);
            weight *= max(chebyshev * chebyshev * chebyshev, 0.05);
        }
        weight = max(weight, 1e-6);
        if (weight < 0.2) weight *= weight * weight / 0.04;
        weight *= trilinear.x * trilinear.y * trilinear.z * probe_active[index];
        sum += weight * textureLod(irradiance_atlas, probe_uv(index, n, IRRADIANCE_TILE, irradiance_size), 0.0).rgb;
        total += weight;
    }
    return total > 1e-5 ? sum / total : vec3(0.0);
}

float lattice_noise(vec2 p) {   /* smooth value noise in 0..1 */
    vec2 cell = floor(p), f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    vec4 corners = fract(sin(vec4(dot(cell, vec2(127.1, 311.7)), dot(cell + vec2(1, 0), vec2(127.1, 311.7)),
                                  dot(cell + vec2(0, 1), vec2(127.1, 311.7)), dot(cell + vec2(1, 1), vec2(127.1, 311.7)))) * 43758.5453);
    return mix(mix(corners.x, corners.y, f.x), mix(corners.z, corners.w, f.x), f.y);
}

float fractal_noise(vec2 p) {   /* three octaves, still in 0..1 */
    return (lattice_noise(p) * 4.0 + lattice_noise(p * 2.03 + 17.0) * 2.0 + lattice_noise(p * 4.01 + 31.0)) / 7.0;
}

float luminance(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }

/* Light from local light i reaching p: inverse square, faded to nothing at LIGHT_RANGE (Karis 2013). */
vec3 local_light(uint i, vec3 p, out vec3 toward) {
    vec3 offset = light_position[i].xyz - p;
    float d2 = max(dot(offset, offset), 1e-6), fade = clamp(1.0 - d2 * d2 / (LIGHT_RANGE * LIGHT_RANGE * LIGHT_RANGE * LIGHT_RANGE), 0.0, 1.0);
    toward = offset * inversesqrt(d2);
    return light_color[i].rgb * fade * fade / max(d2, 0.01);
}

/* How much of local light i reaches p past whatever its cube shadow map saw. Several taps
   spread across a flame-sized source soften the edges; one tap is enough for probes.
   ponytail: the softening is the same at any distance from the blocker, unlike the sun's PCSS. */
float local_shadow(samplerCubeArrayShadow maps, uint i, vec3 p, vec3 n, float noise, int taps) {
    vec3 from_light = p + n * 0.02 - light_position[i].xyz;
    float d = length(from_light), compare = d / LIGHT_RANGE - 0.002;
    if (taps == 1) return texture(maps, vec4(from_light, float(i)), compare);
    vec3 side = normalize(cross(from_light, abs(from_light.y) < 0.99 * d ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0)));
    vec3 other = cross(from_light / d, side);
    float lit = 0.0;
    for (int k = 0; k < taps; k++) {
        float r = sqrt((float(k) + 0.5) / float(taps)) * 0.03, angle = (float(k) + noise) * 2.39996;
        lit += texture(maps, vec4(from_light + (side * cos(angle) + other * sin(angle)) * r, float(i)), compare);
    }
    return lit / float(taps);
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

#ifdef OBJECT_VERTEX
/* A game's object: a model placed by its own matrix. Last frame's gives its motion. */
layout(location = 0) in vec3 position;
layout(location = 1) in vec3 normal;
layout(location = 2) in vec2 texcoord;
layout(location = 0) uniform mat4 transform;        /* to clip space, the model's own matrix included */
layout(location = 4) uniform mat4 model;
layout(location = 5) uniform mat4 previous_model;
out vec3 world_position;
out vec3 world_normal;
out vec2 uv;
out vec4 previous_clip;
void main() {
    world_position = (model * vec4(position, 1.0)).xyz;
    world_normal = mat3(model) * normal;   /* scaled evenly, so the fragment stage's normalize is enough */
    uv = texcoord;
    previous_clip = previous_view_projection * previous_model * vec4(position, 1.0);
    gl_Position = transform * vec4(position, 1.0);
}
#endif

#ifdef SPRAY_VERTEX
/* The fountain's droplets. Each one's flight follows from the time alone: thrown up from the
   spout with its own speed and direction, falling under gravity until it meets the water,
   then thrown again. Drawn as small camera-facing streaks along its velocity. */
out vec3 world_position;
out vec2 corner;
out vec3 facing, across;
out float thinness;   /* how much of a pixel the drop really covers, once widened to one */
out float aerated;    /* how much air a drop carries: it scatters light and reads white */
out vec4 bubble;      /* a foam bubble's centre and radius; radius 0 for a drop */
layout(binding = 6) uniform sampler2D wave_state;

/* A bubble the splashing leaves on the water: it swells, rides the waves, is jostled and carried
   outward, then bursts. Each one is reborn somewhere new in the landing ring when it does. */
void foam_bubble(uint index, const vec2 corner) {
    float life = mix(0.35, 1.6, random(index, 0u)), clock = camera.w + random(index, 1u) * life;
    float age = mod(clock, life);
    uint seed = scramble(index * 7919u + uint(clock / life));   /* this lifetime's own dice */
    vec3 throw_velocity;
    float flight;
    spout_throw(seed % SPOUT_DROPLETS, throw_velocity, flight);
    float spread = random(seed, 1u) * 2.0 * PI, from_landing = sqrt(random(seed, 2u)) * 0.035;
    vec2 p = SPOUT.xz + throw_velocity.xz * flight + vec2(cos(spread), sin(spread)) * from_landing;
    vec2 outward = normalize(p - SPOUT.xz);
    float jostle = random(seed, 3u) * 20.0;
    p += outward * 0.08 * age + vec2(sin(camera.w * 23.0 + jostle), cos(camera.w * 19.0 + jostle * 1.3)) * 0.0025;
    vec2 at = (p - WAVE_ORIGIN) / WAVE_SIZE, texel = 1.0 / vec2(WAVE_CELLS);
    float height = textureLod(wave_state, at, 0.0).r;
    vec2 slope = vec2(textureLod(wave_state, at + vec2(texel.x, 0.0), 0.0).r - textureLod(wave_state, at - vec2(texel.x, 0.0), 0.0).r,
                      textureLod(wave_state, at + vec2(0.0, texel.y), 0.0).r - textureLod(wave_state, at - vec2(0.0, texel.y), 0.0).r);
    p -= slope * 0.6;   /* slides off the waves' crests */

    float size = mix(0.002, 0.008, pow(random(seed, 0u), 2.0));   /* many small, a few large */
    float burst = smoothstep(life - 0.05, life, age);
    float radius = size * smoothstep(0.0, 0.12, age) * (1.0 + burst * 0.35);   /* swells, and stretches as it bursts */
    vec3 centre = vec3(p.x, WATER_LEVEL + max(height, 0.0) + radius * 0.3, p.y);   /* floats high; the drawn water stays flat, so it rides the crests only */
    facing = normalize(camera.xyz - centre);
    across = normalize(cross(vec3(0.0, 1.0, 0.0), facing));
    vec3 up = cross(facing, across);
    vec4 clip_centre = view_projection * vec4(centre, 1.0), clip_side = view_projection * vec4(centre + across * radius, 1.0);
    float pixels = length((clip_side.xy / clip_side.w - clip_centre.xy / clip_centre.w) * resolution.xy * 0.5);
    thinness = min(pixels / 0.7, 1.0) * (1.0 - burst);
    bubble = vec4(centre, radius);
    aerated = 0.0;
    world_position = centre + (across * corner.x + up * corner.y) * radius / max(min(pixels / 0.7, 1.0), 1e-3);
    gl_Position = radius > 0.0 ? view_projection * vec4(world_position, 1.0) : vec4(0.0, 0.0, 2.0, 1.0);
}

/* What a landing throws back up. At our drops' Froude number (about 345) and Weber number
   (about 1700) the regime is "crown and thick jet" (Murphy et al. 2015): a crown sheet rises
   round the crater rim and breaks into small drops, then the collapsing crater shoots a thick
   jet straight up. See Water Physics Reference.md.
   ponytail: the speeds, angles and delays below are estimates in the published ranges, not fits. */
const uint CROWN_DROPS = 9u, SPLASH_MEMBERS = CROWN_DROPS + 1u;   /* the last member is the jet */
const float CRATER_RADIUS = 0.012, CROWN_DELAY = 0.008, JET_DELAY = 0.05;

void main() {
    uint droplet = uint(gl_InstanceID);
    const vec2 CORNERS[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    corner = CORNERS[gl_VertexID];
    if (droplet >= SPOUT_DROPLETS + SPRAY_SPLASH) {
        foam_bubble(droplet - SPOUT_DROPLETS - SPRAY_SPLASH, corner);
        return;
    }
    bubble = vec4(0.0);
    float g = GRAVITY, t;
    vec3 start, velocity0, flight_velocity;
    float flight, radius;
    if (droplet < SPOUT_DROPLETS) {
        start = SPOUT;
        spout_throw(droplet, velocity0, flight);
        t = since_launch(droplet, flight, camera.w);
        radius = 0.003;
        aerated = 0.0;
    } else {   /* thrown up by a spout drop's landing; every tenth spout drop's landings are shown */
        uint splash = (droplet - SPOUT_DROPLETS) / SPLASH_MEMBERS, member = (droplet - SPOUT_DROPLETS) % SPLASH_MEMBERS;
        uint lander = splash * (SPOUT_DROPLETS * SPLASH_MEMBERS / uint(SPRAY_SPLASH));
        spout_throw(lander, flight_velocity, flight);
        float since_landing = since_launch(lander, flight, camera.w);   /* it is relaunched the moment it lands */
        vec3 landing = vec3(SPOUT.x + flight_velocity.x * flight, WATER_LEVEL, SPOUT.z + flight_velocity.z * flight);
        if (member < CROWN_DROPS) {   /* from the crown's rim, outward and steeply up */
            float around = (float(member) + random(droplet, 1u) * 0.7) / float(CROWN_DROPS) * 2.0 * PI;
            float speed = mix(0.6, 1.2, random(droplet, 2u)), elevation = mix(0.9, 1.3, random(droplet, 3u));
            vec2 outward = vec2(cos(around), sin(around));
            start = landing + vec3(outward.x, 0.0, outward.y) * CRATER_RADIUS;
            velocity0 = vec3(outward.x * cos(elevation), sin(elevation), outward.y * cos(elevation)) * speed;
            t = since_landing - CROWN_DELAY;
            radius = 0.0012;
        } else {   /* the jet, straight up from where the crater was */
            start = landing;
            velocity0 = vec3(0.0, mix(0.8, 1.2, random(droplet, 2u)), 0.0);
            t = since_landing - JET_DELAY;
            radius = 0.002;
        }
        aerated = 0.3;
    }
    vec3 centre = start + velocity0 * t + vec3(0.0, -0.5 * g * t * t, 0.0);
    if (t < 0.0 || centre.y < WATER_LEVEL - 0.002) {   /* not yet thrown, or back in the water: not drawn */
        gl_Position = vec4(0.0, 0.0, 2.0, 1.0);
        return;
    }
    vec3 velocity = velocity0 + vec3(0.0, -g * t, 0.0);

    facing = normalize(camera.xyz - centre);
    vec3 along = velocity - facing * dot(velocity, facing);   /* velocity as seen from the camera */
    float speed = length(along);
    along = speed > 1e-3 ? along / speed : vec3(0.0, 1.0, 0.0);
    across = normalize(cross(along, facing));
    /* A drop thinner than a pixel would flicker in and out; draw it a pixel wide and fainter instead. */
    vec4 clip_centre = view_projection * vec4(centre, 1.0), clip_side = view_projection * vec4(centre + across * radius, 1.0);
    float pixels = length((clip_side.xy / clip_side.w - clip_centre.xy / clip_centre.w) * resolution.xy * 0.5);
    thinness = min(pixels / 0.7, 1.0);
    radius /= thinness;
    float length_half = radius + speed * 0.012;   /* stretched by its motion over a frame or so */
    world_position = centre + across * corner.x * radius + along * corner.y * length_half;
    gl_Position = view_projection * vec4(world_position, 1.0);
}
#endif

#ifdef SPRAY_FRAGMENT
/* Drawn after lighting and blended over it: each drop bends the scene behind it, reflects the
   room at grazing angles and catches the sun as a glint. */
layout(binding = 0) uniform sampler2D previous_frame;   /* last frame's lit image: what lies behind the drop */
layout(binding = 1) uniform sampler2DShadow shadow_map;
layout(binding = 2) uniform sampler2D irradiance_atlas;
layout(binding = 3) uniform sampler2D distance_atlas;
layout(binding = 4) uniform samplerCube sky_specular;
layout(binding = 5) uniform sampler2D fog_map;
layout(location = 0) uniform int previous_valid;
const float SPECULAR_LEVELS = 6.0;
in vec3 world_position;
in vec2 corner;
in vec3 facing, across;
in float thinness;
in float aerated;
in vec4 bubble;
out vec4 color;
void main() {
    float edge = dot(corner, corner);
    if (edge > 1.0) discard;   /* a rounded streak, or a bubble's outline */
    vec3 n = normalize(facing * sqrt(1.0 - corner.x * corner.x) + across * corner.x);   /* curved across, like a falling drop */
    vec3 view = normalize(camera.xyz - world_position);
    float nv = max(dot(n, view), 0.0), reflectance = 0.02 + 0.98 * pow(1.0 - nv, 5.0);   /* water's Fresnel */
    vec3 film = vec3(1.0);
    if (bubble.w > 0.0) {   /* a dome of thin film: seen through, it reflects at its rim */
        n = facing * sqrt(1.0 - edge) + across * corner.x + cross(facing, across) * corner.y;
        if (bubble.y + n.y * bubble.w < bubble.y - 0.0003) discard;   /* the half under the water */
        nv = max(dot(n, view), 0.0);
        float face = 0.02 + 0.98 * pow(1.0 - nv, 5.0);
        reflectance = min(2.0 * face / (1.0 + face) * 2.0, 1.0);   /* two faces to the film, near and far side */
        /* Light reflected off the film's two faces interferes: colours that shift with its
           thickness and the viewing angle, as on a soap bubble. */
        float thickness = 0.4 + 0.6 * fractal_noise(corner * 1.5 + bubble.xz * 300.0 + camera.w * 0.7);
        film = 0.7 + 0.3 * cos(2.0 * PI * (thickness * 2.2 / max(nv, 0.25)) + vec3(0.0, 2.1, 4.2));
    }

    vec3 bent = refract(-view, n, 1.0 / 1.33), behind = vec3(0.0);
    vec4 previous = previous_view_projection * vec4(world_position + bent * 0.4, 1.0);   /* ponytail: the scene assumed 0.4 m behind */
    if (previous_valid != 0) behind = textureLod(previous_frame, clamp(previous.xy / previous.w * 0.5 + 0.5, 0.0, 1.0), 0.0).rgb;

    vec3 mirror = reflect(-view, n);
    vec3 reflected = enabled(INDIRECT) ? sample_probes(irradiance_atlas, distance_atlas, world_position, mirror, view)
                                       : textureLod(sky_specular, mirror, 2.0).rgb;
    if (bubble.w > 0.0 && enabled(INDIRECT)) {   /* a smooth film mirrors the sky, dimmed by how much sky this spot sees, as the lighting does */
        vec3 open_sky = textureLod(sky_specular, vec3(0.0, 1.0, 0.0), SPECULAR_LEVELS - 1.0).rgb;
        float seen = clamp(luminance(sample_probes(irradiance_atlas, distance_atlas, world_position, vec3(0.0, 1.0, 0.0), view)) / max(luminance(open_sky), 1e-4), 0.0, 1.0);
        reflected = max(reflected, textureLod(sky_specular, mirror, 1.0).rgb * seen);
    }
    vec4 s = shadow_matrix * vec4(world_position, 1.0);
    float lit = enabled(SHADOWS) ? texture(shadow_map, vec3(s.xy, s.z - 0.0005)) : 1.0;
    vec3 h = normalize(view + sun.xyz);
    float a = 0.08 * 0.08, nl = max(dot(n, sun.xyz), 0.0);
    float glint = ggx_distribution(a * a, max(dot(n, h), 0.0)) * smith_visibility(a, nv, nl) * nl;
    vec3 own = reflected * reflectance * film + sunlight() * lit * min(glint * (bubble.w > 0.0 ? 0.04 : 0.02), 20.0);   /* 0.02: water's Fresnel at the glint */
    vec3 lamps = vec3(0.0);   /* ponytail: no shadows from local lights on drops and bubbles */
    for (uint i = 0u; i < options.z; i++) {
        vec3 toward, light = local_light(i, world_position, toward);
        float light_nl = max(dot(n, toward), 0.0);
        own += light * min(ggx_distribution(a * a, max(dot(n, normalize(view + toward)), 0.0)) * smith_visibility(a, nv, light_nl) * light_nl * 0.02, 20.0);
        lamps += light;
    }
    /* air churned into a drop scatters a little light of its own; a bubble's film does not */
    if (bubble.w == 0.0) own += 0.02 * (enabled(INDIRECT) ? sample_probes(irradiance_atlas, distance_atlas, world_position, view, view) : vec3(0.1))
         + 0.004 * sunlight() * lit + 0.02 * lamps;
    own *= 1.0 + aerated * 3.0;
    if (bubble.w > 0.0) own += reflected * 0.5 * edge * edge;   /* a little milky, brightest at the rim where the film is seen edge-on */
    own *= textureLod(fog_map, gl_FragCoord.xy * resolution.zw, 0.0).a;

    float coverage = (bubble.w > 0.0 ? 1.0 - smoothstep(0.9, 1.0, edge) : (1.0 - smoothstep(0.5, 1.0, edge)) * mix(0.6, 0.85, aerated)) * thinness;
    /* Bubbles sit still long enough that last frame's image already holds them; seen through,
       they would feed on themselves. The film lets the scene through, dimmed by what it reflects. */
    if (previous_valid == 0 || bubble.w > 0.0) color = vec4(own * coverage, reflectance * coverage * (bubble.w > 0.0 ? 1.0 : 0.0));
    else color = vec4((behind * (1.0 - reflectance) + own) * coverage, coverage);   /* premultiplied */
}
#endif

#ifdef FULLSCREEN_VERTEX
out vec2 uv;
void main() {   /* one triangle that covers the screen */
    uv = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(uv * 2.0 - 1.0, 0.0, 1.0);
}
#endif

#if defined(GBUFFER_FRAGMENT) || defined(OBJECT_FRAGMENT) || defined(SHADOW_FRAGMENT) || defined(LIGHT_SHADOW_FRAGMENT)
layout(binding = 0) uniform sampler2D base_color_map;
layout(location = 1) uniform vec4 base_color_factor;
layout(location = 2) uniform vec3 material;   /* metallic, roughness, alpha cutoff (0: opaque, -1: water) */
in vec3 world_position;
in vec3 world_normal;
in vec2 uv;
#endif

#ifdef LIGHT_SHADOW_FRAGMENT
/* A local light's cube shadow map holds the distance to the nearest surface, over LIGHT_RANGE. */
layout(location = 3) uniform vec3 light_at;
void main() {
    if (material.z > 0.0 && texture(base_color_map, uv).a * base_color_factor.a < material.z) discard;
    gl_FragDepth = distance(world_position, light_at) / LIGHT_RANGE;
}
#endif

#ifdef SHADOW_FRAGMENT
void main() {
    if (material.z > 0.0 && texture(base_color_map, uv).a * base_color_factor.a < material.z) discard;
}
#endif

#if defined(GBUFFER_FRAGMENT) || defined(OBJECT_FRAGMENT)   /* the scene's surfaces, and objects': the same but moving */
#ifdef OBJECT_FRAGMENT
in vec4 previous_clip;
#endif
layout(binding = 1) uniform sampler2D normal_map;
layout(binding = 2) uniform sampler2D metallic_roughness_map;
layout(binding = 3) uniform sampler2D wave_state;   /* the pool's simulated surface: height, last height, foam */

/* Where the normal turns faster than a pixel can show, widen the highlight so it does not
   sparkle (Tokuyoshi and Kaplanyan, "Improved Geometric Specular Antialiasing", 2019). */
float antialiased_roughness(vec3 n, float roughness) {
    vec3 n_dx = dFdx(n), n_dy = dFdy(n);
    float variance = 0.25 * (dot(n_dx, n_dx) + dot(n_dy, n_dy)), alpha = roughness * roughness;
    return sqrt(sqrt(clamp(alpha * alpha + min(2.0 * variance, 0.18), 0.0, 1.0)));
}
layout(location = 0) out vec4 out_albedo_metallic;
layout(location = 1) out vec4 out_normal_roughness;
layout(location = 2) out vec4 out_motion;   /* a: 1 where something moved; xy: where it was on screen last frame */

mat3 cotangent_frame(vec3 n, vec3 p, vec2 texcoord) {
    vec3 dp1 = dFdx(p), dp2 = dFdy(p);
    vec2 duv1 = dFdx(texcoord), duv2 = dFdy(texcoord);
    vec3 dp2perp = cross(dp2, n), dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x, b = dp2perp * duv1.y + dp1perp * duv2.y;
    float scale = inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return mat3(t * scale, -b * scale, n);   /* glTF's v runs down the image, its green channel up */
}

/* Ripples: a few travelling waves summed, their slopes giving the surface normal. */
vec3 water_normal(vec2 p, float time) {
    const vec4 WAVES[4] = vec4[4](vec4(0.8, 0.6, 9.0, 1.3), vec4(-0.5, 0.9, 13.0, 1.7),
                                  vec4(0.95, -0.3, 21.0, 2.3), vec4(-0.7, -0.7, 31.0, 2.9));   /* direction, wavenumber, speed */
    vec2 slope = vec2(0.0);
    for (int i = 0; i < 4; i++) {
        vec2 direction = normalize(WAVES[i].xy);
        float k = WAVES[i].z, amplitude = 0.012 / k;
        slope += direction * k * amplitude * cos(dot(direction, p) * k - time * WAVES[i].w);
    }
    /* waves from the drops, simulated */
    vec2 at = (p - WAVE_ORIGIN) / WAVE_SIZE, texel = 1.0 / vec2(WAVE_CELLS), cell = WAVE_SIZE * texel;
    slope += vec2(texture(wave_state, at + vec2(texel.x, 0.0)).r - texture(wave_state, at - vec2(texel.x, 0.0)).r,
                  texture(wave_state, at + vec2(0.0, texel.y)).r - texture(wave_state, at - vec2(0.0, texel.y)).r) / (2.0 * cell);
    return normalize(vec3(-slope.x, 1.0, -slope.y));
}

/* Distance to the nearest of a scatter of points, one per cell, and the way to it (Worley 1996):
   cells of foam bubbles. */
vec3 nearest_bubble(vec2 p) {
    vec2 cell = floor(p), best = vec2(0.0);
    float nearest = 9.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            vec2 c = cell + vec2(x, y);
            vec2 centre = c + fract(sin(vec2(dot(c, vec2(127.1, 311.7)), dot(c, vec2(269.5, 183.3)))) * 43758.5453);
            float d = distance(p, centre);
            if (d < nearest) nearest = d, best = centre - p;
        }
    return vec3(best, nearest);
}

/* Foam on the pool: patches of bubbles carried outward by the water the fountain pushes, drawn
   with two phases of a flow map so the pattern drifts without smearing (Vlachos, "Water Flow in
   Portal 2", SIGGRAPH 2010). Returns how much of the pixel is foam, and the bubbles' slope. */
vec3 foam_on(vec2 p, float time, float air) {
    vec2 from_spout = p - SPOUT.xz;
    vec2 flow = from_spout / max(length(from_spout), 1e-3) * 0.06 * exp(-length(from_spout) / 0.5);   /* as WAVE_COMPUTE drifts the air */
    float amount = clamp(air * 0.8, 0.0, 0.45), cover = 0.0;
    vec2 slope = vec2(0.0);
    for (int i = 0; i < 2; i++) {
        float phase = fract(time * 0.5 + float(i) * 0.5), weight = 1.0 - abs(phase * 2.0 - 1.0);
        vec2 q = p - flow * phase * 2.0 + float(i) * 3.7;
        float churn = 0.6 * fractal_noise(q * 26.0) + 0.4 * fractal_noise(q * 55.0 + time * 1.5);
        float clump = smoothstep(1.0 - amount, 1.12 - amount, churn);
        vec3 bubble = nearest_bubble(q * 160.0);   /* bubbles a few millimetres across */
        float dome = sqrt(max(1.0 - bubble.z * bubble.z * 1.6, 0.0));
        cover += clump * mix(0.55, 1.0, dome) * weight;   /* thin where bubbles meet */
        slope += -bubble.xy * 1.2 * clump * weight;      /* each bubble a small dome */
    }
    return vec3(cover, slope);
}

void main() {
    if (material.z == -2.0) {   /* the lantern: lighting reads roughness above 1 as glowing */
        out_albedo_metallic = vec4(base_color_factor.rgb, 0.0);
        out_normal_roughness = vec4(normalize(world_normal), 2.0);
        out_motion = vec4(0.0);
        return;
    }
    if (material.z < 0.0) {   /* water: dark, nearly a mirror; reflections and Fresnel do the rest */
        /* Air the drops drive into the water: bubbles below whiten it, and where there is
           plenty it breaks the surface as ragged foam (Thürey et al. 2007). */
        float time = camera.w, air = texture(wave_state, (world_position.xz - WAVE_ORIGIN) / WAVE_SIZE).b;
        vec3 foam = foam_on(world_position.xz, time, air);
        vec3 water = mix(base_color_factor.rgb, vec3(0.2, 0.25, 0.25), 1.0 - exp(-air * 0.8));
        vec3 n = normalize(water_normal(world_position.xz, time) + vec3(-foam.y, 0.0, -foam.z));
        out_albedo_metallic = vec4(mix(water, vec3(0.65, 0.67, 0.65), clamp(foam.x, 0.0, 1.0) * 0.85), 0.0);
        out_normal_roughness = vec4(n, antialiased_roughness(n, mix(material.y, 0.5, clamp(foam.x, 0.0, 1.0))));
        out_motion = vec4(0.0);
        return;
    }
    vec3 n = normalize(world_normal);
    if (!gl_FrontFacing) n = -n;
    mat3 frame = cotangent_frame(n, world_position, uv);
    vec4 base = texture(base_color_map, uv) * base_color_factor;
    /* Smaller mip levels average cut-out edges toward transparent, so leaves thin and fizz
       at a distance; scaling alpha up with the level keeps their coverage (Golus 2017). */
    base.a *= 1.0 + max(textureQueryLod(base_color_map, uv).x, 0.0) * 0.25;
    if (base.a < material.z) discard;
    vec3 tangent_normal = texture(normal_map, uv).xyz * 2.0 - 1.0;
    n = normalize(frame * tangent_normal);
    vec2 metallic_roughness = texture(metallic_roughness_map, uv).bg * material.xy;
    float filtered = antialiased_roughness(n, metallic_roughness.y);
    /* Leaves are cut out and not metal (the chains are). A waxy leaf's sheen is broad, and the
       lighting lets sunlight through them; the minus sign tells it which pixels are leaves. */
    bool foliage = material.z > 0.0 && metallic_roughness.x < 0.5;
    /* ponytail: an art fix for Sponza's ivy, whose texture is a dark olive-brown that reads as
       grey metal once its sheen outshines it. Dull, dark leaves are recoloured a living green
       from their own brightness; green leaves and bright flowers are left alone. */
    float brightness = dot(base.rgb, vec3(0.2126, 0.7152, 0.0722));
    float dull = (1.0 - smoothstep(0.0, 0.2, (base.g - max(base.r, base.b)) / max(base.g, 1e-4)))
               * (1.0 - smoothstep(0.08, 0.15, brightness));
    if (foliage) base.rgb = mix(base.rgb, brightness * vec3(0.55, 1.35, 0.35) * 3.0, dull);
    out_albedo_metallic = vec4(base.rgb, metallic_roughness.x);
    out_normal_roughness = foliage ? vec4(n, -max(filtered, 0.55)) : vec4(n, max(filtered, 0.04));
#ifdef OBJECT_FRAGMENT
    out_motion = vec4(previous_clip.xy / previous_clip.w * 0.5 + 0.5, 0.0, 1.0);
#else
    out_motion = vec4(0.0);   /* the scene stands still: the anti-aliasing reprojects it from depth */
#endif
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

#ifdef FOG_FRAGMENT
layout(binding = 0) uniform sampler2D depth_map;
layout(binding = 1) uniform sampler2DShadow shadow_map;
layout(binding = 2) uniform sampler2D irradiance_atlas;
layout(binding = 3) uniform sampler2D distance_atlas;
layout(binding = 4) uniform samplerCubeArrayShadow light_shadows;
in vec2 uv;
out vec4 color;   /* light scattered toward the camera; a: how much of what lies behind still shows */
const float FOG_DENSITY = 0.018, FOG_HEIGHT = 5.0, FOG_REACH = 60.0;
float air_density(vec3 p, float time) {   /* thinner with height; ponytail: ground level taken as y = 0 */
    /* slow drifting dust, two noise layers crossed so it varies in all three directions */
    float dust = fractal_noise(p.xz * 0.35 + vec2(time * 0.05, 0.0)) * fractal_noise(p.zy * 0.35 + vec2(0.0, time * 0.03) + 9.0);
    return FOG_DENSITY * exp(-max(p.y, 0.0) / FOG_HEIGHT) * (0.3 + 2.0 * dust);
}
/* Light a point source scatters toward the camera along the whole ray, integrated exactly:
   the integral of 1 / distance^2 along a line is an arctangent (Sun et al. 2005, "A Practical
   Analytic Single Scattering Model"), so the glow round a fire is smooth at any step count.
   Density and the fog in front are taken where the ray passes the light closest; shadow is
   averaged over the stretch of ray that gathers most of the glow. */
vec3 light_glow(uint i, vec3 start, vec3 direction, float distance, float time, float noise) {
    vec3 to_light = light_position[i].xyz - start;
    float along = dot(to_light, direction), across = max(length(to_light - direction * along), 0.03);   /* no closer than the flame's own size */
    float through = (atan((distance - along) / across) - atan(-along / across)) / across;
    vec3 closest = start + direction * clamp(along, 0.0, distance);
    float density = air_density(closest, time);
    float shadow = 0.0;
    for (int k = 0; k < 2; k++) {
        float t = clamp(along + across * 4.0 * (float(k) + noise - 1.0), 0.0, distance);
        shadow += 0.5 * local_shadow(light_shadows, i, start + direction * t, vec3(0.0), 0.0, 1);
    }
    return light_color[i].rgb * through * density * shadow * exp(-density * clamp(along, 0.0, distance)) / (4.0 * PI);   /* isotropic */
}
void main() {
    if (!enabled(FOG)) {
        color = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }
    vec3 start = camera.xyz, ray = world_from_depth(uv, textureLod(depth_map, uv, 0.0).r) - start;
    float distance = min(length(ray), FOG_REACH);
    vec3 direction = ray / length(ray);
    const int STEPS = 16;   /* jittered each frame, and anti-aliasing averages the frames */
    float step_length = distance / float(STEPS), noise = pixel_noise(gl_FragCoord.xy);
    float g = 0.6, mu = dot(direction, sun.xyz);
    float phase = (1.0 - g * g) / (4.0 * PI * pow(1.0 + g * g - 2.0 * g * mu, 1.5));   /* Henyey-Greenstein: dust scatters forward */
    vec3 sun_light = sunlight() * phase;
    vec3 ambient = enabled(INDIRECT) ? sample_probes(irradiance_atlas, distance_atlas, start + direction * distance * 0.5, -direction, -direction)
                                     : vec3(0.0);   /* light bounced into the air, from the probes halfway along */
    float transmittance = 1.0, time = camera.w;
    vec3 scattered = vec3(0.0);
    for (int i = 0; i < STEPS; i++) {
        vec3 p = start + direction * ((float(i) + noise) * step_length);
        vec4 s = shadow_matrix * vec4(p, 1.0);
        float lit = texture(shadow_map, vec3(s.xy, s.z - 0.0005));
        float step_transmittance = exp(-air_density(p, time) * step_length);
        scattered += transmittance * (sun_light * lit + ambient) * (1.0 - step_transmittance);
        transmittance *= step_transmittance;
    }
    for (uint i = 0u; i < options.z; i++) scattered += light_glow(i, start, direction, distance, time, noise);
    color = vec4(scattered, transmittance);
}
#endif

#ifdef LIGHTING_FRAGMENT
layout(binding = 0) uniform sampler2D albedo_metallic_map;
layout(binding = 1) uniform sampler2D normal_roughness_map;
layout(binding = 2) uniform sampler2D depth_map;
layout(binding = 3) uniform sampler2D occlusion_map;
layout(binding = 4) uniform samplerCube sky_specular;
layout(binding = 5) uniform sampler2DShadow shadow_map;
layout(binding = 6) uniform sampler2D irradiance_atlas;
layout(binding = 7) uniform sampler2D distance_atlas;
layout(binding = 8) uniform sampler2D fog_map;
layout(binding = 9) uniform sampler2D shadow_depth;      /* the shadow map again, read as plain depth */
layout(binding = 10) uniform sampler2D previous_frame;   /* last frame's lit image, for reflections */
layout(binding = 11) uniform samplerCubeArrayShadow light_shadows;
layout(binding = 12) uniform sampler2D traced_reflections;   /* quarter size; a: 1 where traced */
layout(location = 0) uniform int previous_valid;
in vec2 uv;
out vec4 color;

const float SPECULAR_LEVELS = 6.0;

vec4 through_fog(vec3 radiance) {
    vec4 fog = textureLod(fog_map, uv, 0.0);
    return vec4(radiance * fog.a + fog.rgb, 1.0);
}

/* Soft shadows that harden where the caster meets the receiver: find the average depth of
   the blockers, then filter over the penumbra the sun's disc casts from that far
   (Fernando, "Percentage-Closer Soft Shadows", 2005). */
const float SUN_ANGULAR_RADIUS = 0.012;   /* ponytail: about 2.5x the real sun, so the softening reads at a glance */
float sun_shadow(vec3 p, vec3 n) {
    if (!enabled(SHADOWS)) return 1.0;
    vec4 s = shadow_matrix * vec4(p + n * 0.03, 1.0);   /* pushed off the surface against self-shadowing */
    float per_metre = length(vec3(shadow_matrix[0][0], shadow_matrix[1][0], shadow_matrix[2][0]));   /* shadow-map units per metre */
    float angle = pixel_noise(gl_FragCoord.xy) * 2.0 * PI;
    const int COUNT = 16;
    float search = 8.0 * SUN_ANGULAR_RADIUS * per_metre;   /* blockers up to 8 m away can shade this point */
    float blocker_sum = 0.0, blockers = 0.0;
    for (int i = 0; i < COUNT; i++) {
        float r = sqrt((float(i) + 0.5) / float(COUNT)) * search, a = float(i) * 2.39996 + angle;
        float d = textureLod(shadow_depth, s.xy + r * vec2(cos(a), sin(a)), 0.0).r;
        if (d < s.z - 0.0002) blocker_sum += d, blockers += 1.0;
    }
    if (blockers == 0.0) return 1.0;
    float distance_to_blocker = (s.z - blocker_sum / blockers) / per_metre;
    float radius = max(distance_to_blocker * SUN_ANGULAR_RADIUS * per_metre, 1.5 / 4096.0);
    float lit = 0.0;
    for (int i = 0; i < COUNT; i++) {
        float r = sqrt((float(i) + 0.5) / float(COUNT)) * radius, a = float(i) * 2.39996 + angle + 1.0;
        lit += texture(shadow_map, vec3(s.xy + r * vec2(cos(a), sin(a)), s.z - 0.0002));
    }
    return lit / float(COUNT);
}

float distance_behind(vec3 q, out vec2 screen) {   /* how far q lies behind what the camera sees there; 0 if off screen or sky */
    vec4 clip = view_projection * vec4(q, 1.0);
    screen = clip.xy / clip.w * 0.5 + 0.5;
    if (clip.w <= 0.0 || any(lessThan(screen, vec2(0.0))) || any(greaterThan(screen, vec2(1.0)))) return -1e30;
    float scene_depth = textureLod(depth_map, screen, 0.0).r;
    if (scene_depth == 1.0) return -1.0;
    return distance(camera.xyz, q) - distance(camera.xyz, world_from_depth(screen, scene_depth));
}

/* Reflections of what is on screen: march the reflected ray against the depth buffer and
   read last frame's image where it lands, as Unreal does; the sky probe covers the rest
   (McGuire and Mara, "Efficient GPU Screen-Space Ray Tracing", 2014). */
vec4 screen_reflection(vec3 p, vec3 r, float roughness) {
    if (!enabled(REFLECTIONS) || previous_valid == 0 || roughness > 0.3) return vec4(0.0);
    const int STEPS = 40;
    float t = 0.05 * (1.0 + pixel_noise(gl_FragCoord.xy + 17.0) * 0.2), previous_t = 0.0;
    vec2 screen;
    for (int i = 0; i < STEPS; i++) {
        float behind = distance_behind(p + r * t, screen);
        if (behind == -1e30) break;
        if (behind > 0.0 && behind < 0.15 + t * 0.08) {   /* passed behind a surface, not far: a hit */
            float low = previous_t, high = t;
            for (int j = 0; j < 5; j++) {   /* home in on the crossing */
                float middle = (low + high) * 0.5;
                if (distance_behind(p + r * middle, screen) > 0.0) high = middle; else low = middle;
            }
            vec4 previous = previous_view_projection * vec4(p + r * high, 1.0);
            vec2 previous_uv = previous.xy / previous.w * 0.5 + 0.5, edge = min(previous_uv, 1.0 - previous_uv);
            float fade = smoothstep(0.0, 0.08, min(edge.x, edge.y))         /* thin out toward the screen's edges */
                       * (1.0 - smoothstep(0.1, 0.3, roughness))            /* rougher surfaces use the probes, which blur the room */
                       * (1.0 - smoothstep(0.75, 1.0, float(i) / float(STEPS)));
            return vec4(textureLod(previous_frame, previous_uv, 0.0).rgb, fade);
        }
        previous_t = t;
        t *= 1.2;
    }
    return vec4(0.0);
}

vec3 reflected_light(vec3 n, vec3 view, vec3 l, vec3 diffuse_color, vec3 f0, float a) {   /* per unit irradiance */
    vec3 h = normalize(view + l);
    float nl = max(dot(n, l), 0.0), nv = max(dot(n, view), 1e-4), nh = max(dot(n, h), 0.0), vh = max(dot(view, h), 0.0);
    return (diffuse_color / PI + ggx_distribution(a * a, nh) * smith_visibility(a, nv, nl) * fresnel(f0, vh)) * nl;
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
        color = through_fog(sky + min(sun_light * disc * 2000.0, vec3(30000.0)));
        return;
    }
    vec4 albedo_metallic = texelFetch(albedo_metallic_map, pixel, 0);
    vec4 normal_roughness = texelFetch(normal_roughness_map, pixel, 0);
    if (normal_roughness.a > 1.5) {   /* the lantern's glass: its own light */
        color = through_fog(albedo_metallic.rgb * 15.0);
        return;
    }
    vec3 albedo = albedo_metallic.rgb, n = normalize(normal_roughness.xyz);
    float metallic = albedo_metallic.a, roughness = abs(normal_roughness.a);
    bool foliage = normal_roughness.a < 0.0;
    vec3 diffuse_color = albedo * (1.0 - metallic), f0 = mix(vec3(0.04), albedo, metallic);
    float nv = max(dot(n, view), 1e-4), a = roughness * roughness;

    vec3 l = sun.xyz;
    float nl = max(dot(n, l), 0.0);
    vec3 direct = reflected_light(n, view, l, diffuse_color, f0, a) * sun_light * (nl > 0.0 ? sun_shadow(p, n) : 0.0);
    vec3 through_leaves = vec3(0.0);   /* local light coming through a leaf from behind */
    float noise = pixel_noise(gl_FragCoord.xy + 11.0);
    for (uint i = 0u; i < options.z; i++) {
        vec3 toward, light = local_light(i, p, toward);
        float facing_light = dot(n, toward);
        if (max(light.r, max(light.g, light.b)) < 1e-4 || (facing_light <= 0.0 && !foliage)) continue;
        float lit = enabled(SHADOWS) ? local_shadow(light_shadows, i, p, facing_light > 0.0 ? n : -n, noise, 8) : 1.0;
        direct += reflected_light(n, view, toward, diffuse_color, f0, a) * light * lit;
        through_leaves += light * max(-facing_light, 0.0) * lit;
    }

    /* Irradiance is kept divided by pi (the cosine-weighted mean of incoming light), so albedo multiplies it directly. */
    float visibility = texelFetch(occlusion_map, pixel, 0).r;
    vec3 sky_irradiance = textureLod(sky_specular, n, SPECULAR_LEVELS - 1.0).rgb;
    vec3 irradiance = enabled(INDIRECT) ? sample_probes(irradiance_atlas, distance_atlas, p, n, view) : sky_irradiance;
    vec3 ambient = diffuse_color * irradiance * multi_bounce(visibility, diffuse_color);
    /* Sky reflections dimmed where the probes see less light than open sky, as Unreal does with its lightmaps. */
    float reflection_scale = enabled(INDIRECT) ? clamp(luminance(irradiance) / max(luminance(sky_irradiance), 1e-4), 0.0, 1.0) : 1.0;
    vec3 mirror = reflect(-view, n);
    vec3 reflected = textureLod(sky_specular, mirror, roughness * (SPECULAR_LEVELS - 1.0)).rgb * reflection_scale;
    /* Rougher surfaces reflect a blur of the room, which the probes already hold: their light
       from around the mirror direction agrees with what the screen-space rays find. */
    if (enabled(INDIRECT))
        reflected = mix(reflected, sample_probes(irradiance_atlas, distance_atlas, p, mirror, view), smoothstep(0.1, 0.5, roughness));
    /* rough surfaces scatter the reflected ray; the anti-aliasing averages the noise away */
    vec2 spread = (vec2(pixel_noise(gl_FragCoord.xy + 3.0), pixel_noise(gl_FragCoord.xy + 7.0)) - 0.5) * a;
    vec3 tangent = normalize(cross(abs(mirror.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), mirror));
    vec3 ray = normalize(mirror + tangent * spread.x + cross(mirror, tangent) * spread.y);
    vec4 traced = textureLod(traced_reflections, uv, 0.0);
    if (traced.a > 0.0) reflected = mix(reflected, traced.rgb / traced.a, traced.a * (1.0 - smoothstep(0.15, 0.3, roughness)));   /* off screen: the ray-traced view */
    vec4 on_screen = screen_reflection(p + n * 0.02, ray, roughness);
    reflected = mix(reflected, on_screen.rgb, on_screen.a);
    float specular_occlusion = clamp(pow(nv + visibility, exp2(-16.0 * a - 1.0)) - 1.0 + visibility, 0.0, 1.0);
    ambient += reflected * environment_brdf(f0, roughness, nv) * specular_occlusion;
    /* Thin leaves pass on about as much light as they reflect, coloured by their own pigment
       (Jacquemoud and Baret, "PROSPECT", 1990): sun and room light seen through from behind. */
    if (foliage) {
        vec3 transmittance = diffuse_color * 0.8;
        float through = max(-dot(n, l), 0.0);
        if (through > 0.0) direct += transmittance / PI * sun_light * through * sun_shadow(p, -n);
        direct += transmittance / PI * through_leaves;
        vec3 behind = enabled(INDIRECT) ? sample_probes(irradiance_atlas, distance_atlas, p, -n, view)
                                        : textureLod(sky_specular, -n, SPECULAR_LEVELS - 1.0).rgb;
        ambient += transmittance * behind * visibility;
    }
    color = through_fog(direct + ambient);
}
#endif

#ifdef MATERIAL_COLOR_COMPUTE
layout(local_size_x = 1) in;
layout(binding = 0) uniform sampler2D base_color_map;
layout(std430, binding = 4) buffer MaterialColors { vec4 material_colors[]; };
layout(location = 0) uniform uint material_index;
layout(location = 1) uniform vec4 factor;
void main() { material_colors[material_index] = textureLod(base_color_map, vec2(0.5), 20.0) * factor; }   /* the smallest level is the average */
#endif

#if defined(PROBE_TRACE_COMPUTE) || defined(REFLECTION_TRACE_COMPUTE)
/* Ray tracing through our own BVH, and the light leaving what a ray hits. */
layout(std430, binding = 2) readonly buffer BvhNodes { vec4 nodes[]; };           /* two per node */
layout(std430, binding = 3) readonly buffer BvhTriangles { vec4 triangles[]; };   /* three per triangle */
layout(std430, binding = 4) readonly buffer MaterialColors { vec4 material_colors[]; };
float box_entry(vec3 origin, vec3 inverse_direction, vec4 low, vec4 high, float limit) {   /* 1e30 for a miss */
    vec3 t0 = (low.xyz - origin) * inverse_direction, t1 = (high.xyz - origin) * inverse_direction;
    vec3 near = min(t0, t1), far = max(t0, t1);
    float entry = max(max(near.x, near.y), max(near.z, 0.0)), exit = min(min(far.x, far.y), min(far.z, limit));
    return entry <= exit ? entry : 1e30;
}

/* A ray usually needs about 50 steps, but one grazing along a floor or wall can need over a
   thousand, and a wave of 64 rays runs as long as its slowest. Nearer children go first, so by
   this budget the ray has almost always met its true hit already; it keeps the best so far. One
   that found nothing by then reports UNKNOWN, never a miss, or indoor rays would see the sky.
   Reflection rays get less: an unknown one falls back to the reflection cube and the screen-space
   hit on top, which look the same, and it halves the pass (5.0 to 2.4 ms over the pool). Probe
   rays darken the bounce light below 480. */
#ifdef REFLECTION_TRACE_COMPUTE
const uint TRACE_STEPS = 200u;
#else
const uint TRACE_STEPS = 480u;
#endif
const uint MISSED = 0xFFFFFFFFu, UNKNOWN = 0xFFFFFFFEu;

/* Closest triangle along the ray, nearer child first, skipping boxes beyond the closest hit so far. */
float trace(vec3 origin, vec3 direction, float limit, out uint hit) {
    vec3 safe = mix(direction, vec3(1e-8), lessThan(abs(direction), vec3(1e-8)));
    vec3 inverse_direction = 1.0 / safe;
    uint stack[44];   /* more than the BVH's depth limit of 40 */
    float stack_entry[44];
    uint depth = 0u;
    uint node = 0u;
    hit = 0xFFFFFFFFu;
    for (uint steps = 0u; steps < TRACE_STEPS; steps++) {
        vec4 low = nodes[node * 2u], high = nodes[node * 2u + 1u];
        uint first = floatBitsToUint(low.w), count = floatBitsToUint(high.w);
        if (count > 0u) {
            for (uint t = first; t < first + count; t++) {   /* Möller-Trumbore */
                vec3 p0 = triangles[t * 3u].xyz, e1 = triangles[t * 3u + 1u].xyz, e2 = triangles[t * 3u + 2u].xyz;
                vec3 pv = cross(direction, e2);
                float det = dot(e1, pv);
                if (abs(det) < 1e-12) continue;
                float inverse_det = 1.0 / det;
                vec3 tv = origin - p0;
                float u = dot(tv, pv) * inverse_det;
                if (u < 0.0 || u > 1.0) continue;
                vec3 qv = cross(tv, e1);
                float v = dot(direction, qv) * inverse_det;
                if (v < 0.0 || u + v > 1.0) continue;
                float d = dot(e2, qv) * inverse_det;
                if (d > 1e-4 && d < limit) limit = d, hit = t;
            }
        } else {
            float left = box_entry(origin, inverse_direction, nodes[first * 2u], nodes[first * 2u + 1u], limit);
            float right = box_entry(origin, inverse_direction, nodes[first * 2u + 2u], nodes[first * 2u + 3u], limit);
            if (min(left, right) < 1e29) {
                if (max(left, right) < 1e29) {
                    stack[depth] = left <= right ? first + 1u : first;
                    stack_entry[depth++] = max(left, right);
                }
                node = left <= right ? first : first + 1u;
                continue;
            }
        }
        do {
            if (depth == 0u) return limit;
            node = stack[--depth];
        } while (stack_entry[depth] >= limit);
    }
    if (hit == MISSED) hit = UNKNOWN;
    return limit;
}

/* Light leaving a ray's hit, from its material's average colour: the sun, the local lights,
   the light probes' bounce and any glow of its own (Lumen shades hits much like this). */
vec3 hit_light(vec3 p, vec3 n, uint material, vec3 direction, bool with_bounce, sampler2DShadow sun_map,
               samplerCubeArrayShadow local_maps, sampler2D irradiance_atlas, sampler2D distance_atlas) {
    vec4 surface = material_colors[material & 0x7FFFFFFFu];
    if (surface.w < 0.0) return surface.rgb * -surface.w;   /* glowing glass */
    vec4 s = shadow_matrix * vec4(p + n * 0.05, 1.0);
    vec3 light = sunlight() * max(dot(n, sun.xyz), 0.0) * texture(sun_map, vec3(s.xy, s.z - 0.0003)) / PI;
    for (uint i = 0u; i < options.z; i++) {
        vec3 toward, local = local_light(i, p, toward);
        float facing_light = dot(n, toward);
        if (facing_light > 0.0) light += local * facing_light * local_shadow(local_maps, i, p, n, 0.0, 1) / PI;
    }
    if (with_bounce) light += sample_probes(irradiance_atlas, distance_atlas, p, n, -direction);
    return surface.rgb * light;
}
#endif

#ifdef PROBE_TRACE_COMPUTE
layout(local_size_x = 64) in;
layout(binding = 0) uniform sampler2DShadow shadow_map;
layout(binding = 1) uniform samplerCube sky;
layout(binding = 2) uniform sampler2D irradiance_atlas;
layout(binding = 3) uniform sampler2D distance_atlas;
layout(binding = 4) uniform samplerCubeArrayShadow light_shadows;
layout(rgba16f, binding = 0) uniform writeonly image2D ray_results;   /* x: ray, y: probe slot; a: distance, negative inside geometry */
layout(location = 1) uniform uint probe_phase;
layout(location = 2) uniform uint probe_step;
layout(location = 3) uniform int first_update;

void main() {
    uint slot = gl_GlobalInvocationID.x / PROBE_RAYS, ray = gl_GlobalInvocationID.x % PROBE_RAYS;
    uint index = slot * probe_step + probe_phase;
    if (index >= probe_total() || (first_update == 0 && probe_active[index] == 0.0)) return;   /* walls never move */
    vec3 origin = probe_position(probe_cell(index)), direction = ray_direction(ray);
    uint triangle;
    float distance = trace(origin, direction, 1e4, triangle);
    vec4 result = vec4(textureLod(sky, direction, 0.0).rgb, 1e4);
    if (triangle == UNKNOWN) result = vec4(0.0);   /* distance 0: the probe filters leave it out */
    else if (triangle != MISSED) {
        uint material = floatBitsToUint(triangles[triangle * 3u].w);
        vec3 n = normalize(cross(triangles[triangle * 3u + 1u].xyz, triangles[triangle * 3u + 2u].xyz));
        bool back = dot(n, direction) > 0.0;
        if (back && (material & 0x80000000u) == 0u) {
            result = vec4(0.0, 0.0, 0.0, -distance);   /* the back of a closed surface: this probe is inside it */
        } else {
            if (back) n = -n;
            vec3 p = origin + direction * distance;
            result = vec4(hit_light(p, n, material, direction, first_update == 0, shadow_map, light_shadows, irradiance_atlas, distance_atlas), distance);
        }
    }
    imageStore(ray_results, ivec2(ray, slot), result);
}
#endif

#if defined(PROBE_IRRADIANCE_COMPUTE) || defined(PROBE_DISTANCE_COMPUTE)
#ifdef PROBE_IRRADIANCE_COMPUTE
const int TILE = IRRADIANCE_TILE;
layout(rgba16f, binding = 1) uniform image2D atlas;
#else
const int TILE = DISTANCE_TILE;
layout(rg16f, binding = 1) uniform image2D atlas;
#endif
layout(local_size_x = TILE, local_size_y = TILE) in;   /* one group per probe, one thread per atlas texel */
layout(rgba16f, binding = 0) uniform readonly image2D ray_results;
layout(location = 1) uniform uint probe_phase;
layout(location = 2) uniform uint probe_step;
layout(location = 3) uniform int first_update;
shared vec4 rays[PROBE_RAYS];
shared vec3 directions[PROBE_RAYS];
shared uint backfaces;

void main() {
    uint slot = gl_WorkGroupID.x, index = slot * probe_step + probe_phase, local = gl_LocalInvocationIndex;
    if (index >= probe_total() || (first_update == 0 && probe_active[index] == 0.0)) return;
    if (local == 0u) backfaces = 0u;
    barrier();
    for (uint r = local; r < PROBE_RAYS; r += uint(TILE * TILE)) {
        rays[r] = imageLoad(ray_results, ivec2(r, slot));
        directions[r] = rays[r].a == 0.0 ? vec3(0.0) : ray_direction(r);   /* a ray that gave up weighs nothing */
        if (rays[r].a < 0.0) atomicAdd(backfaces, 1u);
    }
    barrier();

    /* Border texels repeat the interior texel across the octahedron's fold, so filtering never mixes in another probe. */
    int n = TILE - 2;
    ivec2 texel = ivec2(gl_LocalInvocationID.xy), source = clamp(texel, ivec2(1), ivec2(n));
    bool left = texel.x == 0, right = texel.x == n + 1, top = texel.y == 0, bottom = texel.y == n + 1;
    if ((left || right) && (top || bottom)) source = ivec2(left ? n : 1, top ? n : 1);
    else if (top || bottom) source = ivec2(n + 1 - texel.x, top ? 1 : n);
    else if (left || right) source = ivec2(left ? 1 : n, n + 1 - texel.y);
    vec3 direction = octahedral_decode((vec2(source - 1) + 0.5) / float(n) * 2.0 - 1.0);

    vec4 sum = vec4(0.0);
    float weight_sum = 0.0;
    for (uint r = 0u; r < PROBE_RAYS; r++) {
        float w = max(0.0, dot(direction, directions[r]));
#ifdef PROBE_DISTANCE_COMPUTE
        w = pow(w, 50.0);   /* a narrow lobe: distance is a per-direction quantity */
        float d = min(abs(rays[r].a), probe_grid.w * 1.5);
        sum.xy += vec2(d, d * d) * w;
#else
        sum.rgb += rays[r].rgb * w;
#endif
        weight_sum += w;
    }
    vec4 result = weight_sum > 1e-5 ? sum / weight_sum : vec4(0.0);
    ivec2 pixel = probe_tile(index, TILE) + texel;
    imageStore(atlas, pixel, mix(result, imageLoad(atlas, pixel), first_update != 0 ? 0.0 : 0.8));   /* each probe updates every few frames */
#ifdef PROBE_IRRADIANCE_COMPUTE
    if (local == 0u) probe_active[index] = float(backfaces) < 0.25 * float(PROBE_RAYS) ? 1.0 : 0.0;
#endif
}
#endif

#ifdef ANTI_ALIASING_FRAGMENT
layout(binding = 0) uniform sampler2D current_map;
layout(binding = 1) uniform sampler2D history_map;
layout(binding = 2) uniform sampler2D depth_map;
layout(binding = 3) uniform sampler2D motion_map;
layout(location = 0) uniform int history_valid;
layout(location = 1) uniform vec3 jitter;   /* where this frame's samples sit, in pixels from each pixel's centre */
layout(location = 2) uniform vec4 display;   /* the output's size: width, height and their inverses; resolution is the render's */
in vec2 uv;
out vec4 color;

vec3 to_ycocg(vec3 c) { return vec3(c.r * 0.25 + c.g * 0.5 + c.b * 0.25, c.r * 0.5 - c.b * 0.5, -c.r * 0.25 + c.g * 0.5 - c.b * 0.25); }
vec3 from_ycocg(vec3 c) { return vec3(c.x + c.y - c.z, c.x + c.z, c.x - c.y - c.z); }
/* Blending in a compressed range stops single bright pixels from dominating (Karis 2014). */
vec3 compress(vec3 c) { return c / (1.0 + max(c.r, max(c.g, c.b))); }
vec3 expand(vec3 c) { return c / max(1.0 - max(c.r, max(c.g, c.b)), 1e-4); }

vec3 history_sample(vec2 at) {   /* Catmull-Rom filtering in five bilinear reads keeps the history sharp */
    vec2 position = at * display.xy, center = floor(position - 0.5) + 0.5, f = position - center;
    vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f)), w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f)), w3 = f * f * (-0.5 + 0.5 * f), w12 = w1 + w2;
    vec2 p0 = (center - 1.0) * display.zw, p3 = (center + 2.0) * display.zw;
    vec2 p12 = (center + w2 / w12) * display.zw;
    vec3 sum = texture(history_map, vec2(p12.x, p0.y)).rgb * (w12.x * w0.y)
             + texture(history_map, vec2(p0.x, p12.y)).rgb * (w0.x * w12.y)
             + texture(history_map, p12).rgb * (w12.x * w12.y)
             + texture(history_map, vec2(p3.x, p12.y)).rgb * (w3.x * w12.y)
             + texture(history_map, vec2(p12.x, p3.y)).rgb * (w12.x * w3.y);
    float weight = w12.x * w0.y + w0.x * w12.y + w12.x * w12.y + w3.x * w12.y + w12.x * w3.y;
    return max(sum / weight, vec3(0.0));
}

void main() {
    /* Upscaling: this output pixel's centre, in render pixels, and the render pixel whose
       jittered sample lies nearest it (Karis 2014; as in TSR and FSR 2). */
    vec2 position = uv * resolution.xy;
    ivec2 pixel = clamp(ivec2(floor(position - jitter.xy)), ivec2(0), ivec2(resolution.xy) - 1);
    if (!enabled(ANTI_ALIASING) || history_valid == 0) {
        color = vec4(textureLod(current_map, uv, 0.0).rgb, 1.0);
        return;
    }
    /* Rebuild this pixel's centre from the jittered samples around it, weighted by distance,
       so the sub-pixel jitter does not make the image tremble. */
    vec3 current = vec3(0.0);
    float current_weight = 0.0;
    for (int y = -1; y <= 1; y++)
        for (int x = -1; x <= 1; x++) {
            vec2 offset = vec2(pixel + ivec2(x, y)) + 0.5 + jitter.xy - position;
            float w = exp(-2.29 * dot(offset, offset));   /* Gaussian fit to Blackman-Harris */
            current += max(texelFetch(current_map, clamp(pixel + ivec2(x, y), ivec2(0), ivec2(resolution.xy) - 1), 0).rgb, 0.0) * w;
            current_weight += w;
        }
    current /= current_weight;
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
    /* the depth there was drawn nudged by the jitter; undo it so a still scene reads its history in place */
    vec4 motion = texelFetch(motion_map, closest_pixel, 0);   /* moving things say where they were themselves */
    vec2 was = motion.a > 0.0 ? motion.xy : previous.xy / previous.w * 0.5 + 0.5;
    vec2 history_uv = uv - (closest_uv + jitter.xy * resolution.zw - was);

    mean /= 9.0;
    vec3 deviation = sqrt(max(square / 9.0 - mean * mean, 0.0)) * 1.25;
    vec3 history = to_ycocg(compress(history_sample(history_uv)));
    vec3 offset = history - mean, extent = max(deviation, 1e-5);   /* clip the history toward the neighbourhood's colour range */
    float distance_out = max(abs(offset.x) / extent.x, max(abs(offset.y) / extent.y, abs(offset.z) / extent.z));
    if (distance_out > 1.0) history = mean + offset / distance_out;

    /* Keep more history where this frame and the history agree, less where they differ, so
       high-contrast edges stop flickering (Salvi; Pedersen, "Temporal Reprojection
       Anti-Aliasing in INSIDE", GDC 2016). */
    vec3 now = to_ycocg(compress(current));
    float difference = abs(now.x - history.x) / max(now.x, max(history.x, 0.2));
    float keep = mix(0.88, 0.97, (1.0 - difference) * (1.0 - difference));
    if (any(lessThan(history_uv, vec2(0.0))) || any(greaterThan(history_uv, vec2(1.0)))) keep = 0.0;
    vec3 result = mix(now, history, keep);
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
        float average = clamp(sums[0] / weights[0], -12.0, 6.0);   /* limits, as a camera's range has */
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

#ifdef WAVE_COMPUTE
/* One step of the damped wave equation over the pool, and the air carried on it
   (Tessendorf, iWave; Chentanez and Müller 2010). r: height, g: last step's height, b: air. */
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2D previous_state;
layout(rgba32f, binding = 0) uniform writeonly image2D next_state;
const float WAVE_SPEED = 0.4;   /* m/s: ring waves from drops spread at about this */
const float VISCOUS_MIX = 0.02;   /* ponytail: tuned by eye; far above water's true viscosity, which acts below our cell size */
void main() {
    ivec2 cell = ivec2(gl_GlobalInvocationID.xy), last = WAVE_CELLS - 1;
    if (any(greaterThan(cell, last))) return;
    vec2 cell_size = WAVE_SIZE / vec2(WAVE_CELLS), p = WAVE_ORIGIN + (vec2(cell) + 0.5) * cell_size;
    vec4 here = texelFetch(previous_state, cell, 0);
    /* neighbours past the edge read the edge itself: the pool's walls reflect the waves */
    vec2 around = texelFetch(previous_state, min(cell + ivec2(1, 0), last), 0).rg + texelFetch(previous_state, max(cell - ivec2(1, 0), 0), 0).rg
                + texelFetch(previous_state, min(cell + ivec2(0, 1), last), 0).rg + texelFetch(previous_state, max(cell - ivec2(0, 1), 0), 0).rg;
    float courant = WAVE_SPEED * WAVE_STEP / cell_size.x;
    /* Viscosity smooths the surface's motion, which stills short ripples far faster than long
       waves (damping grows with wavenumber squared, as Lamb gives for real water). */
    float velocity = here.r - here.g, velocity_around = around.x - around.y;
    velocity += VISCOUS_MIX * (velocity_around - 4.0 * velocity);
    float height = here.r + velocity * 0.998 + courant * courant * (around.x - 4.0 * here.r);
    height -= here.r * 0.0005;   /* settles back to the pool's level over some seconds, whatever rounding adds */
    /* air drifts outward from the fountain with the water it pushes, and rises out over a couple of seconds */
    vec2 from_spout = p - SPOUT.xz;
    float r = length(from_spout);
    vec2 drift = from_spout / max(r, 1e-3) * 0.06 * exp(-r / 0.5);
    float air = texture(previous_state, (p - drift * WAVE_STEP - WAVE_ORIGIN) / WAVE_SIZE).b * exp(-WAVE_STEP / 0.6);
    if (all(greaterThan(p, vec2(-0.6, -0.4))) && all(lessThan(p, vec2(-0.4, -0.1)))) height = 0.0, air = 0.0;   /* the plinth */
    imageStore(next_state, cell, vec4(height, here.r, air, 0.0));
}
#endif

#ifdef IMPACT_VERTEX
/* Each spout drop that met the water during this step pushes a crater into the wave grid. */
layout(location = 0) uniform float step_end;
out vec2 strength;   /* depth of the crater, air driven in */
void main() {
    strength = vec2(0.004, 0.3);   /* a crater 4 mm deep at the centre, spread over a few cells */
    uint droplet = uint(gl_VertexID);
    vec3 velocity0;
    float flight;
    spout_throw(droplet, velocity0, flight);
    bool landed = since_launch(droplet, flight, step_end) < WAVE_STEP;   /* relaunched as it lands */
    vec2 landing = SPOUT.xz + velocity0.xz * flight;
    gl_PointSize = 5.0;
    gl_Position = landed ? vec4((landing - WAVE_ORIGIN) / WAVE_SIZE * 2.0 - 1.0, 0.0, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
}
#endif

#ifdef IMPACT_FRAGMENT
in vec2 strength;
out vec4 push;
void main() {
    vec2 d = gl_PointCoord * 2.0 - 1.0;
    float r2 = dot(d, d), w = exp(-3.0 * r2);
    /* a crater with the water it pushed aside heaped round its rim: no water made or lost */
    push = vec4(-strength.x * (1.0 - 3.0 * r2) * w, 0.0, strength.y * w, 0.0);   /* and air driven into the water */
}
#endif

#ifdef REFLECTION_TRACE_COMPUTE
/* Reflections of what the screen cannot see: one ray per pixel of a quarter-size image, traced
   through the BVH from smooth surfaces only. The lighting pass prefers screen-space hits, which
   carry texture, and falls back to these (as Lumen does). */
layout(local_size_x = 8, local_size_y = 8) in;
layout(binding = 0) uniform sampler2DShadow shadow_map;
layout(binding = 1) uniform samplerCube sky;
layout(binding = 2) uniform sampler2D irradiance_atlas;
layout(binding = 3) uniform sampler2D distance_atlas;
layout(binding = 4) uniform samplerCubeArrayShadow light_shadows;
layout(binding = 5) uniform sampler2D depth_map;
layout(binding = 6) uniform sampler2D normal_roughness_map;
layout(rgba16f, binding = 0) uniform writeonly image2D reflections;   /* a: 1 where a ray was traced */
const float TRACED_ROUGHNESS = 0.3;   /* rougher surfaces reflect the probes' blur; the lighting pass uses the same limit */
void main() {
    ivec2 cell = ivec2(gl_GlobalInvocationID.xy);
    if (any(greaterThanEqual(cell, imageSize(reflections)))) return;
    ivec2 pixel = min(cell * 4 + ivec2(options.y & 3u, (options.y >> 2u) & 3u), ivec2(resolution.xy) - 1);   /* a different one of the sixteen each frame */
    float depth = texelFetch(depth_map, pixel, 0).r;
    vec4 normal_roughness = texelFetch(normal_roughness_map, pixel, 0);
    float roughness = abs(normal_roughness.a);
    if (depth == 1.0 || roughness > TRACED_ROUGHNESS || normal_roughness.a > 1.5 || !enabled(REFLECTIONS)) {
        imageStore(reflections, cell, vec4(0.0));
        return;
    }
    vec3 p = world_from_depth((vec2(pixel) + 0.5) * resolution.zw, depth), view = normalize(camera.xyz - p);
    vec3 n = normalize(normal_roughness.xyz), mirror = reflect(-view, n);
    /* rough surfaces scatter the ray; the anti-aliasing averages the noise away */
    vec2 spread = (vec2(pixel_noise(vec2(pixel) + 3.0), pixel_noise(vec2(pixel) + 7.0)) - 0.5) * roughness * roughness;
    vec3 tangent = normalize(cross(abs(mirror.y) < 0.99 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), mirror));
    vec3 ray = normalize(mirror + tangent * spread.x + cross(mirror, tangent) * spread.y);
    uint triangle;
    float distance = trace(p + n * 0.01, ray, 100.0, triangle);
    if (triangle == UNKNOWN) {   /* as if no ray was traced: the lighting falls back to the reflection cube */
        imageStore(reflections, cell, vec4(0.0));
        return;
    }
    vec3 radiance = textureLod(sky, ray, 0.0).rgb;
    if (triangle != MISSED) {
        vec3 hit_normal = normalize(cross(triangles[triangle * 3u + 1u].xyz, triangles[triangle * 3u + 2u].xyz));
        if (dot(hit_normal, ray) > 0.0) hit_normal = -hit_normal;
        radiance = hit_light(p + ray * distance, hit_normal, floatBitsToUint(triangles[triangle * 3u].w), ray, enabled(INDIRECT),
                             shadow_map, light_shadows, irradiance_atlas, distance_atlas);
    }
    imageStore(reflections, cell, vec4(radiance, 1.0));
}
#endif

#if defined(BALL_VERTEX) || defined(BALL_FRAGMENT) || defined(WAKE_VERTEX) || defined(CRATE_VERTEX)
struct Ball { vec4 position; vec4 orientation; vec4 previous_position; vec4 previous_orientation; vec4 color; vec4 wake; };   /* position.w: radius */
layout(std430, binding = 7) readonly buffer Balls { Ball balls[]; };   /* filled by simulate_balls in viewer.c */
#endif

#ifdef BALL_VERTEX
/* The physics' balls, each a sphere built from the vertex number alone. */
layout(location = 0) uniform mat4 transform;
out vec3 world_normal, local_normal;
out vec4 previous_clip;
flat out int ball;
const int BALL_SLICES = 24, BALL_STACKS = 16;   /* BALL_VERTICES in viewer.c */
vec3 rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    const ivec2 CORNERS[6] = ivec2[6](ivec2(0, 0), ivec2(1, 0), ivec2(1, 1), ivec2(0, 0), ivec2(1, 1), ivec2(0, 1));
    int quad = gl_VertexID / 6;
    ivec2 at = ivec2(quad % BALL_SLICES, quad / BALL_SLICES) + CORNERS[gl_VertexID % 6];
    float around = float(at.x) / float(BALL_SLICES) * 2.0 * PI, down = float(at.y) / float(BALL_STACKS) * PI;
    local_normal = vec3(sin(down) * cos(around), cos(down), sin(down) * sin(around));
    Ball b = balls[gl_InstanceID];
    ball = gl_InstanceID;
    world_normal = rotate(b.orientation, local_normal);
    previous_clip = previous_view_projection * vec4(b.previous_position.xyz + rotate(b.previous_orientation, local_normal) * b.position.w, 1.0);
    gl_Position = transform * vec4(b.position.xyz + world_normal * b.position.w, 1.0);
}
#endif

#ifdef BALL_FRAGMENT
/* Painted wooden balls: a pale band round the middle and a spot on top, so their turning shows. */
in vec3 world_normal, local_normal;
in vec4 previous_clip;
flat in int ball;
layout(location = 0) out vec4 out_albedo_metallic;
layout(location = 1) out vec4 out_normal_roughness;
layout(location = 2) out vec4 out_motion;
void main() {
    vec3 paint = balls[ball].color.rgb;
    float band = 1.0 - smoothstep(0.1, 0.13, abs(local_normal.y)), spot = smoothstep(0.93, 0.95, local_normal.y);
    out_albedo_metallic = vec4(mix(paint, vec3(0.75, 0.7, 0.6), max(band, spot)), 0.0);
    out_normal_roughness = vec4(normalize(world_normal), 0.4);
    out_motion = vec4(previous_clip.xy / previous_clip.w * 0.5 + 0.5, 0.0, 1.0);
}
#endif

#ifdef BALL_SHADOW_FRAGMENT
void main() {}
#endif

#ifdef WAKE_VERTEX
/* Each ball in the pool pushes its wake into the wave grid: the water it moved aside this frame,
   and air where it plunged in. */
out vec2 strength;
void main() {
    Ball b = balls[gl_VertexID];
    strength = b.wake.xy;
    gl_PointSize = 4.0 * b.position.w / (WAVE_SIZE.x / float(WAVE_CELLS.x));   /* twice the ball's width */
    bool stirring = b.wake.x != 0.0 || b.wake.y != 0.0;
    gl_Position = stirring ? vec4((b.position.xz - WAVE_ORIGIN) / WAVE_SIZE * 2.0 - 1.0, 0.0, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);
}
#endif

#ifdef FLAME_VERTEX
/* A flame in each hanging bowl: an upright card turned to face the camera, sitting just under
   the bowl's light (local lights 1 and on). */
out vec2 card;   /* x: -1..1 across, y: 0 at the base to 1 at the tip */
flat out uint fire;
const float FLAME_WIDTH = 0.26, FLAME_HEIGHT = 0.36;
void main() {
    const vec2 CORNERS[6] = vec2[6](vec2(-1, 0), vec2(1, 0), vec2(1, 1), vec2(-1, 0), vec2(1, 1), vec2(-1, 1));
    card = CORNERS[gl_VertexID];
    fire = uint(gl_InstanceID) + 1u;
    vec3 base = light_position[fire].xyz - vec3(0.0, 0.11, 0.0);
    vec3 toward = camera.xyz - base;
    vec3 across = normalize(vec3(toward.z, 0.0, -toward.x));
    gl_Position = view_projection * vec4(base + across * card.x * FLAME_WIDTH * 0.5 + vec3(0.0, card.y * FLAME_HEIGHT, 0.0), 1.0);
}
#endif

#ifdef FLAME_FRAGMENT
/* Fire from noise rising through a teardrop: the noise scrolls upward faster than the flame,
   bends its edges and tears tongues off the top; colour follows temperature, white-yellow in
   the core through orange to a dull red where it fades (a blackbody ramp, ponytail: by eye). */
in vec2 card;
flat in uint fire;
out vec4 color;
void main() {
    float time = camera.w + float(fire) * 7.3;
    vec2 rising = vec2(card.x * 1.5, card.y * 2.2 - time * 2.6);
    float turbulence = fractal_noise(rising * 2.0) - 0.5, flicker = fractal_noise(vec2(time * 1.7, float(fire) * 3.1));
    float tongues = fractal_noise(vec2(card.x * 4.0, card.y * 3.0 - time * 3.4)) - 0.5;   /* finer, faster: tongues licking off the top */
    float x = card.x + turbulence * 0.8 * card.y;   /* the higher, the more it sways */
    float y = card.y * (0.8 + 0.4 * flicker) + turbulence * 0.3 + tongues * 0.6 * card.y;
    float width = 0.85 * pow(clamp(1.0 - y, 0.0, 1.0), 0.8) * sqrt(clamp(y * 4.0, 0.0, 1.0));
    float heat = clamp(1.0 - abs(x) / max(width, 1e-3), 0.0, 1.0) * clamp(1.0 - y * 0.9, 0.0, 1.0);
    heat *= smoothstep(0.0, 0.08, card.y);   /* the base sits in the bowl */
    vec3 fire_color = mix(vec3(0.9, 0.12, 0.02), vec3(1.0, 0.55, 0.12), smoothstep(0.1, 0.45, heat));
    fire_color = mix(fire_color, vec3(1.0, 0.92, 0.7), smoothstep(0.55, 0.9, heat));
    float brightness = luminance(light_color[fire].rgb) / 2.2;   /* the light's flicker */
    color = vec4(fire_color * smoothstep(0.02, 0.3, heat) * heat * 14.0 * brightness, 0.0);
}
#endif

#if defined(DEPTH_OF_FIELD_FRAGMENT) || defined(MOTION_BLUR_FRAGMENT)
/* What a camera adds: depth of field, focused on whatever is at the centre of the screen, and
   motion blur over half a frame (a 180 degree shutter). Gathered, not scattered: each pixel
   takes in the neighbours whose blur reaches it (Jimenez 2014, "Next Generation Post Processing
   in Call of Duty: Advanced Warfare"). Depth of field runs before the anti-aliasing, on the
   jittered render with its own depth, so the anti-aliasing averages its noise and the edges
   that shift with the jitter; after it, they flickered. Motion blur runs after, so the history
   stays sharp. ponytail: no tile pass, so blurred foreground keeps a hard edge over sharp
   background; add a max-blur tile pass if that shows. */
layout(binding = 0) uniform sampler2D image;
layout(binding = 1) uniform sampler2D depth_map;
layout(binding = 2) uniform sampler2D motion_map;
layout(location = 0) uniform vec4 display;   /* the output's size and its inverse */
in vec2 uv;
out vec4 color;
#endif

#ifdef DEPTH_OF_FIELD_FRAGMENT
const float APERTURE = 5.0, MOST_BLUR = 8.0;   /* pixels of blur per dioptre away from focus, and the most, at 1080p */
float dioptres_at(vec2 at) { return 1.0 / length(world_from_depth(at, textureLod(depth_map, at, 0.0).r) - camera.xyz); }
float blur_at(vec2 at, float focus) {   /* a thin lens blurs by the difference in 1 / distance */
    return min(APERTURE * abs(focus - dioptres_at(at)), MOST_BLUR) * display.y / 1080.0;
}
void main() {
    color = textureLod(image, uv, 0.0);
    if (!enabled(LENS)) return;
    float noise = pixel_noise(gl_FragCoord.xy);
    float focus = 0.0;   /* averaged over a patch, so focusing near an edge does not swap with the jitter */
    for (int i = 0; i < 9; i++) focus += dioptres_at(vec2(0.5) + vec2(i % 3 - 1, i / 3 - 1) * 0.02) / 9.0;
    float blur = blur_at(uv, focus);
    if (blur < 0.5) return;
    vec3 sum = color.rgb;
    float total = 1.0;
    for (int i = 0; i < 16; i++) {   /* a golden-angle spiral filling the blur disc */
        float r = sqrt((float(i) + noise) / 16.0) * blur, angle = float(i) * 2.39996 + noise * 6.2832;
        vec2 at = uv + vec2(cos(angle), sin(angle)) * r * display.zw;
        float reach = clamp(blur_at(at, focus) - r + 1.0, 0.0, 1.0);   /* only neighbours blurred enough to reach here */
        sum += textureLod(image, at, 0.0).rgb * reach;
        total += reach;
    }
    color.rgb = sum / total;
}
#endif

#ifdef MOTION_BLUR_FRAGMENT
void main() {
    color = textureLod(image, uv, 0.0);
    if (!enabled(LENS)) return;
    float noise = pixel_noise(gl_FragCoord.xy);
    float depth = textureLod(depth_map, uv, 0.0).r;
    vec4 motion = textureLod(motion_map, uv, 0.0);
    vec4 previous = previous_view_projection * vec4(world_from_depth(uv, depth), 1.0);
    vec2 moved = (uv - (motion.a > 0.0 ? motion.xy : previous.xy / previous.w * 0.5 + 0.5)) * 0.5;   /* half the frame's motion */
    float moved_pixels = length(moved * display.xy);
    if (moved_pixels <= 1.0) return;
    moved *= min(moved_pixels, 40.0) / moved_pixels;
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 8; i++) sum += textureLod(image, uv - moved * ((float(i) + noise) / 8.0 - 0.5), 0.0).rgb;
    color.rgb = sum / 8.0;
}
#endif

#ifdef CRATE_VERTEX
/* The physics' crates, each a box built from the vertex number alone; they follow the balls in
   the same buffer, their color holding their half size. */
layout(location = 0) uniform mat4 transform;
layout(location = 1) uniform int first_crate;
out vec3 world_normal, face_position;
out vec4 previous_clip;
flat out vec4 size;   /* half size; w: which crate */
flat out vec3 face_axis;
vec3 rotate(vec4 q, vec3 v) { return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v); }
void main() {
    const vec2 CORNERS[6] = vec2[6](vec2(-1, -1), vec2(1, -1), vec2(1, 1), vec2(-1, -1), vec2(1, 1), vec2(-1, 1));
    int face = gl_VertexID / 6, axis = face >> 1;
    float side = (face & 1) == 0 ? 1.0 : -1.0;
    vec2 corner = CORNERS[gl_VertexID % 6];
    vec3 local = vec3(0.0), normal = vec3(0.0);
    normal[axis] = side;
    local[axis] = side;
    local[(axis + 1) % 3] = corner.x * side;   /* flipped on the far side so both faces wind the same way */
    local[(axis + 2) % 3] = corner.y;
    Ball b = balls[first_crate + gl_InstanceID];
    size = b.color;
    face_axis = vec3(axis == 0, axis == 1, axis == 2);
    face_position = local * size.xyz;
    world_normal = rotate(b.orientation, normal);
    previous_clip = previous_view_projection * vec4(b.previous_position.xyz + rotate(b.previous_orientation, face_position), 1.0);
    gl_Position = transform * vec4(b.position.xyz + rotate(b.orientation, face_position), 1.0);
}
#endif

#ifdef CRATE_FRAGMENT
/* Pine crates: planks with grain and dark gaps between them, a frame of darker boards round each
   face, and a nail at each corner of the frame. */
in vec3 world_normal, face_position;
in vec4 previous_clip;
flat in vec4 size;
flat in vec3 face_axis;
layout(location = 0) out vec4 out_albedo_metallic;
layout(location = 1) out vec4 out_normal_roughness;
layout(location = 2) out vec4 out_motion;
void main() {
    /* the face's own two directions, in metres from its centre */
    vec2 at = face_axis.x > 0.5 ? face_position.yz : face_axis.y > 0.5 ? face_position.zx : face_position.xy;
    vec2 half_size = face_axis.x > 0.5 ? size.yz : face_axis.y > 0.5 ? size.zx : size.xy;
    const float FRAME = 0.045, PLANK = 0.095;
    vec2 from_edge = half_size - abs(at);
    bool frame = min(from_edge.x, from_edge.y) < FRAME;
    float plank = floor((at.y + half_size.y) / PLANK), across = fract((at.y + half_size.y) / PLANK);
    float grain_along = frame && from_edge.y < FRAME ? at.x : frame ? at.y : at.x;   /* frame boards run along their edge */
    float seed = plank * 3.7 + size.w * 11.0 + dot(face_axis, vec3(1.0, 2.0, 3.0)) * 5.0;
    float grain = fractal_noise(vec2(grain_along * 3.0, (frame ? min(from_edge.x, from_edge.y) : across) * 40.0 + seed));
    vec3 wood = mix(vec3(0.42, 0.27, 0.13), vec3(0.62, 0.45, 0.25), grain) * (0.85 + 0.3 * fract(sin(seed) * 43758.5));
    if (frame) wood *= 0.7;
    float gap = frame ? 0.0 : 1.0 - smoothstep(0.0, 0.06, min(across, 1.0 - across));
    wood *= 1.0 - 0.75 * gap;
    vec2 nail_at = half_size - FRAME * 0.5 - abs(at);
    float nail = 1.0 - smoothstep(0.004, 0.007, length(nail_at));
    out_albedo_metallic = vec4(mix(wood, vec3(0.25), nail), nail);
    out_normal_roughness = vec4(normalize(world_normal), mix(0.75, 0.35, nail));
    out_motion = vec4(previous_clip.xy / previous_clip.w * 0.5 + 0.5, 0.0, 1.0);
}
#endif

#ifdef SCREEN_VERTEX
/* The game's 2D layer: quads in the order it drew them, in window pixels from the top-left. Each is
   a glyph of text, a rounded rectangle or an image (Quad.kind.x: 0, 1, 2). */
struct Quad { vec4 rect; vec4 source; vec4 color; vec4 kind; };   /* rect: x, y, width, height; source: the same in texels; kind.y: corner radius */
layout(std430, binding = 6) readonly buffer Quads { Quad quads[]; };
layout(location = 0) uniform vec4 screen;   /* width, height, 1 / width, 1 / height */
out vec2 source_at, from_centre;
flat out vec4 quad_color, quad_kind;
flat out vec2 half_size;
void main() {
    const vec2 CORNERS[6] = vec2[6](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));
    Quad q = quads[gl_VertexID / 6];
    vec2 corner = CORNERS[gl_VertexID % 6], pixel = q.rect.xy + corner * q.rect.zw;
    source_at = q.source.xy + corner * q.source.zw;
    half_size = q.rect.zw * 0.5;
    from_centre = (corner - 0.5) * q.rect.zw;
    quad_color = q.color;
    quad_kind = q.kind;
    gl_Position = vec4(pixel * screen.zw * 2.0 - 1.0, 0.0, 1.0);   /* row 0 is the top: the output comes out top row first */
}
#endif

#ifdef SCREEN_FRAGMENT
layout(binding = 0) uniform sampler2D source;   /* the font atlas, or the image */
in vec2 source_at, from_centre;
flat in vec4 quad_color, quad_kind;
flat in vec2 half_size;
layout(location = 0) out vec4 out_color;   /* premultiplied */
void main() {
    vec2 at = source_at / vec2(textureSize(source, 0));
    if (quad_kind.x == 0.0) {
        /* Text: the atlas holds each texel's distance to the glyph's edge, 0.5 on it (Green 2007),
           so the edge is cut sharp at any size, softened over one pixel. A dark halo a little
           outside keeps it readable over bright and dark scenes alike. */
        float distance = texture(source, at).r, pixel = 0.7 * length(vec2(dFdx(distance), dFdy(distance)));
        float fill = smoothstep(0.5 - pixel, 0.5 + pixel, distance), halo = smoothstep(0.3 - pixel, 0.4 + pixel, distance);
        out_color = vec4(quad_color.rgb * fill, max(fill, 0.6 * halo)) * quad_color.a;
    } else if (quad_kind.x == 1.0) {
        /* A rounded rectangle: the distance to its edge, smoothed over one pixel. */
        float radius = min(quad_kind.y, min(half_size.x, half_size.y));
        vec2 q = abs(from_centre) - half_size + radius;
        float distance = length(max(q, vec2(0.0))) + min(max(q.x, q.y), 0.0) - radius;
        out_color = vec4(quad_color.rgb, 1.0) * quad_color.a * clamp(0.5 - distance, 0.0, 1.0);
    } else {
        vec4 texel = texture(source, at);   /* an image, tinted */
        out_color = vec4(texel.rgb * quad_color.rgb, 1.0) * texel.a * quad_color.a;
    }
}
#endif
