/* The mixer behind game.h's sounds: mono clips played as voices, mixed to stereo at 48 kHz and
   handed to the platform's sound device (sound_device_* in linux.c). A placed voice is quieter
   the further it is from the listener and pans as the listener turns. */

#include "game.h"

#define RATE 48000
#define MAX_SOUNDS 32
#define MAX_VOICES 32
#define MIX_FRAMES 4800   /* at most 100 ms a call; the device asks for less */

typedef struct { float *samples; u32 count; float step; } Sound;   /* step: samples a frame at RATE */
typedef struct {
    u32 sound, generation, playing, loop, placed;
    float at, volume, position[3];
} Voice;

static struct {
    Sound sounds[MAX_SOUNDS];
    Voice voices[MAX_VOICES];
    u32 sound_count, open;
    float mix[MIX_FRAMES * 2];
} audio;

u32 sound_create(const float *samples, u32 count, u32 rate) {
    if (audio.sound_count == MAX_SOUNDS) fail("sound_create: 32 sounds at most");
    if (!count || !rate) fail("sound_create: an empty sound");
    Sound *s = &audio.sounds[audio.sound_count];
    s->samples = allocate_memory((u64)count * 4);
    memcpy(s->samples, samples, (u64)count * 4);
    s->count = count, s->step = (float)rate / RATE;
    return audio.sound_count++;
}

static u32 little16(const u8 *p) { return p[0] | (u32)p[1] << 8; }
static u32 little32(const u8 *p) { return little16(p) | little16(p + 2) << 16; }

u32 sound_load(const char *path) {
    u64 size;
    const u8 *file = read_file(path, &size);
    if (!file || size < 12 || little32(file) != 0x46464952 /* RIFF */ || little32(file + 8) != 0x45564157 /* WAVE */) {
        print(path);
        fail(": not a WAV file");
    }
    u32 channels = 0, rate = 0, bits = 0;
    for (u64 at = 12; at + 8 <= size;) {   /* chunks: four letters, a length, the bytes */
        u32 id = little32(file + at), length = little32(file + at + 4);
        const u8 *chunk = file + at + 8;
        if (at + 8 + length > size) break;
        if (id == 0x20746D66 /* fmt  */ && length >= 16) {
            if (little16(chunk) != 1) break;   /* PCM only */
            channels = little16(chunk + 2), rate = little32(chunk + 4), bits = little16(chunk + 14);
        }
        if (id == 0x61746164 /* data */ && channels && bits == 16) {
            u32 count = length / (2 * channels);
            float *mono = allocate_memory((u64)count * 4 + 4);
            for (u32 i = 0; i < count; i++) {   /* channels averaged into one */
                float sum = 0;
                for (u32 c = 0; c < channels; c++) sum += (float)(i16)little16(chunk + (i * channels + c) * 2);
                mono[i] = sum / (32768.0f * (float)channels);
            }
            u32 sound = sound_create(mono, count, rate);
            release_memory(mono, (u64)count * 4 + 4);
            return sound;
        }
        at += 8 + length + (length & 1);
    }
    print(path);
    fail(": only 16-bit PCM WAV files are supported");
}

u32 sound_play(u32 sound, const float *position, float volume, int loop) {
    if (sound >= audio.sound_count) fail("sound_play: no such sound");
    u32 slot = 0;
    while (slot < MAX_VOICES && audio.voices[slot].playing) slot++;
    if (slot == MAX_VOICES) return 0xFFFFFFFFu;   /* every voice busy: this one goes unheard */
    Voice *voice = &audio.voices[slot];
    *voice = (Voice){ .sound = sound, .generation = voice->generation + 1, .playing = 1, .loop = (u32)!!loop, .volume = volume };
    if (position) sound_move(slot + voice->generation * MAX_VOICES, position);
    return slot + voice->generation * MAX_VOICES;
}

static Voice *find_voice(u32 voice) {   /* 0 once it has finished and its slot gone to another */
    Voice *v = &audio.voices[voice % MAX_VOICES];
    return voice != 0xFFFFFFFFu && v->playing && v->generation == voice / MAX_VOICES ? v : 0;
}

void sound_move(u32 voice, const float position[3]) {
    Voice *v = find_voice(voice);
    if (!v) return;
    v->placed = 1;
    for (int i = 0; i < 3; i++) v->position[i] = position[i];
}

void sound_stop(u32 voice) {
    Voice *v = find_voice(voice);
    if (v) v->playing = 0;
}

/* Each voice's loudness in each ear, from where it is: full within a metre, then falling as the
   distance grows; panned by how far to the listener's right it is, keeping the power even. */
static void ear_gains(const Voice *v, const float listener[3], const float right[3], float *left_gain, float *right_gain) {
    if (!v->placed) {
        *left_gain = *right_gain = v->volume * 0.7071f;
        return;
    }
    float to[3], distance = 0, pan = 0;
    for (int i = 0; i < 3; i++) to[i] = v->position[i] - listener[i], distance += to[i] * to[i];
    distance = square_root(distance);
    if (distance > 1e-3f) pan = (to[0] * right[0] + to[1] * right[1] + to[2] * right[2]) / distance;
    float gain = v->volume / (distance > 1 ? distance : 1);
    *left_gain = gain * square_root(0.5f * (1 - pan));
    *right_gain = gain * square_root(0.5f * (1 + pan));
}

void audio_start(void) {
    audio.open = (u32)sound_device_open(RATE);
    if (!audio.open) print("No sound: no PulseAudio or PipeWire sound server answered\n");
}

void audio_mix(const float listener[3], const float right[3]) {
    if (!audio.open) return;
    u32 frames = sound_device_wanted();
    if (frames > MIX_FRAMES) frames = MIX_FRAMES;
    if (!frames) return;
    memset(audio.mix, 0, frames * 8);
    for (u32 i = 0; i < MAX_VOICES; i++) {
        Voice *v = &audio.voices[i];
        if (!v->playing) continue;
        const Sound *s = &audio.sounds[v->sound];
        float left_gain, right_gain;
        ear_gains(v, listener, right, &left_gain, &right_gain);
        for (u32 f = 0; f < frames; f++) {
            if (v->at >= (float)s->count) {
                if (!v->loop) {
                    v->playing = 0;
                    break;
                }
                v->at -= (float)s->count;
            }
            u32 k = (u32)v->at;
            float between = v->at - (float)k, next = s->samples[k + 1 < s->count ? k + 1 : 0];
            float sample = s->samples[k] + (next - s->samples[k]) * between;   /* a clip at another rate, linearly resampled */
            audio.mix[f * 2] += sample * left_gain;
            audio.mix[f * 2 + 1] += sample * right_gain;
            v->at += s->step;
        }
    }
    for (u32 i = 0; i < frames * 2; i++) audio.mix[i] = audio.mix[i] > 1 ? 1 : audio.mix[i] < -1 ? -1 : audio.mix[i];
    sound_device_write(audio.mix, frames);
}
