#include "cineforja.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static float clampf_a(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void write_u16_le(FILE *fp, uint16_t v) {
    unsigned char b[2] = {(unsigned char)(v & 0xFF), (unsigned char)((v >> 8) & 0xFF)};
    fwrite(b, 1, 2, fp);
}

static void write_u32_le(FILE *fp, uint32_t v) {
    unsigned char b[4] = {
        (unsigned char)(v & 0xFF),
        (unsigned char)((v >> 8) & 0xFF),
        (unsigned char)((v >> 16) & 0xFF),
        (unsigned char)((v >> 24) & 0xFF)
    };
    fwrite(b, 1, 4, fp);
}

static int write_wav_mono_f32_to_i16(const char *path, const float *samples, size_t count, int sr) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    uint32_t data_bytes = (uint32_t)(count * 2);
    fwrite("RIFF", 1, 4, fp);
    write_u32_le(fp, 36 + data_bytes);
    fwrite("WAVEfmt ", 1, 8, fp);
    write_u32_le(fp, 16);
    write_u16_le(fp, 1); /* PCM */
    write_u16_le(fp, 1); /* mono */
    write_u32_le(fp, (uint32_t)sr);
    write_u32_le(fp, (uint32_t)(sr * 2));
    write_u16_le(fp, 2);
    write_u16_le(fp, 16);
    fwrite("data", 1, 4, fp);
    write_u32_le(fp, data_bytes);

    for (size_t i = 0; i < count; i++) {
        float s = clampf_a(samples[i], -1.0f, 1.0f);
        int16_t v = (int16_t)(s * 32767.0f);
        write_u16_le(fp, (uint16_t)v);
    }
    fclose(fp);
    return 0;
}

/* Load arbitrary audio format as mono float32 PCM via ffmpeg pipe (zero C libs!) */
static float *load_audio_mono_f32(const char *path, int target_sr, size_t *out_count) {
    char cmd[CF_MAX_PATH * 2];
    snprintf(cmd, sizeof(cmd),
             "ffmpeg -v error -i '%s' -ac 1 -ar %d -f f32le - 2>/dev/null",
             path, target_sr);
    FILE *fp = popen(cmd, "r");
    if (!fp) return NULL;

    size_t cap = (size_t)target_sr * 16;
    size_t len = 0;
    float *buf = malloc(cap * sizeof(float));
    if (!buf) { pclose(fp); return NULL; }

    for (;;) {
        if (len + 4096 > cap) {
            cap *= 2;
            float *nb = realloc(buf, cap * sizeof(float));
            if (!nb) break;
            buf = nb;
        }
        size_t got = fread(buf + len, sizeof(float), 4096, fp);
        if (got == 0) break;
        len += got;
    }
    pclose(fp);
    *out_count = len;
    return buf;
}

/* Synthesize a clean formant-based test voice WAV for --selftest */
int cf_audio_generate_test_voice(const char *out_wav, double duration_sec, int sample_rate) {
    size_t n = (size_t)(duration_sec * sample_rate);
    float *buf = calloc(n, sizeof(float));
    if (!buf) return -1;
    for (size_t i = 0; i < n; i++) {
        double t = (double)i / sample_rate;
        /* Syllable rhythm envelope */
        double env = 0.5 + 0.5 * sin(t * 9.5);
        env = env > 0.2 ? (env - 0.2) * 1.25 : 0.0;
        double f0 = 135.0 + 18.0 * sin(t * 2.1);
        double sig = 0.45 * sin(2.0 * M_PI * f0 * t)
                   + 0.25 * sin(2.0 * M_PI * (520.0 + 260.0 * sin(t * 3.0)) * t)
                   + 0.14 * sin(2.0 * M_PI * (1400.0 + 400.0 * cos(t * 4.5)) * t);
        buf[i] = (float)(sig * env * 0.55);
    }
    int rc = write_wav_mono_f32_to_i16(out_wav, buf, n, sample_rate);
    free(buf);
    return rc;
}

/* Real DSP voice enhancer:
 * 1) High-pass 80 Hz rumble filter
 * 2) Adaptive noise gate
 * 3) Presence peaking EQ around 3.2 kHz
 * 4) Soft-knee dynamics compressor
 * 5) True-peak soft limiter + LUFS loudness normalization */
int cf_audio_enhance_wav(const char *in_path, const char *out_path,
                         float denoise_amt, float presence_db,
                         float comp_ratio, float target_lufs,
                         cf_audio_report_t *report) {
    const int sr = 48000;
    size_t count = 0;
    float *x = load_audio_mono_f32(in_path, sr, &count);
    if (!x || count == 0) {
        free(x);
        return -1;
    }

    float *y = calloc(count, sizeof(float));
    if (!y) { free(x); return -1; }

    /* 1-pole high-pass at 80 Hz */
    float hp_rc = 1.0f / (2.0f * (float)M_PI * 80.0f);
    float dt = 1.0f / (float)sr;
    float hp_a = hp_rc / (hp_rc + dt);
    float hp_prev_x = 0.0f, hp_prev_y = 0.0f;

    /* Peaking EQ biquad coefficients for 3.2 kHz presence */
    float A = powf(10.0f, presence_db / 40.0f);
    float w0 = 2.0f * (float)M_PI * 3200.0f / (float)sr;
    float alpha = sinf(w0) / (2.0f * 1.2f);
    float b0 = 1.0f + alpha * A;
    float b1 = -2.0f * cosf(w0);
    float b2 = 1.0f - alpha * A;
    float a0 = 1.0f + alpha / A;
    float a1 = -2.0f * cosf(w0);
    float a2 = 1.0f - alpha / A;
    b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    float eq_x1 = 0, eq_x2 = 0, eq_y1 = 0, eq_y2 = 0;

    float env = 0.0f;
    float gate_thresh = 0.008f + denoise_amt * 0.025f;
    float comp_thresh = 0.18f;
    float comp_env = 0.0f;
    double sum_sq = 0.0;
    float peak = 0.0f;

    for (size_t i = 0; i < count; i++) {
        /* High-pass */
        float s = hp_a * (hp_prev_y + x[i] - hp_prev_x);
        hp_prev_x = x[i];
        hp_prev_y = s;

        /* Envelope & smooth noise gate */
        float ab = fabsf(s);
        env = ab > env ? env * 0.90f + ab * 0.10f : env * 0.9992f + ab * 0.0008f;
        if (env < gate_thresh) {
            float g = clampf_a(env / (gate_thresh + 1e-6f), 0.12f, 1.0f);
            s *= g;
        }

        /* Presence EQ */
        float eq_out = b0 * s + b1 * eq_x1 + b2 * eq_x2 - a1 * eq_y1 - a2 * eq_y2;
        eq_x2 = eq_x1; eq_x1 = s;
        eq_y2 = eq_y1; eq_y1 = eq_out;
        s = eq_out;

        /* Compressor */
        float c_ab = fabsf(s);
        comp_env = c_ab > comp_env ? comp_env * 0.92f + c_ab * 0.08f : comp_env * 0.999f + c_ab * 0.001f;
        if (comp_env > comp_thresh && comp_ratio > 1.01f) {
            float over = comp_env / comp_thresh;
            float gain = powf(over, (1.0f / comp_ratio) - 1.0f);
            s *= gain;
        }
        y[i] = s;
        sum_sq += (double)s * (double)s;
        if (fabsf(s) > peak) peak = fabsf(s);
    }

    /* LUFS approximation -> normalize to target_lufs + soft limiter */
    float rms = sqrtf((float)(sum_sq / (double)count) + 1e-9f);
    float cur_lufs = 20.0f * log10f(rms) - 0.691f;
    float norm_gain = powf(10.0f, (target_lufs - cur_lufs) / 20.0f);
    norm_gain = clampf_a(norm_gain, 0.25f, 8.0f);

    double out_sq = 0.0;
    float out_peak = 0.0f;
    for (size_t i = 0; i < count; i++) {
        float s = y[i] * norm_gain;
        /* Soft true-peak limiter around -1 dBTP (0.891) */
        s = 0.891f * tanhf(s / 0.891f);
        y[i] = s;
        out_sq += (double)s * (double)s;
        if (fabsf(s) > out_peak) out_peak = fabsf(s);
    }

    if (report) {
        float orms = sqrtf((float)(out_sq / (double)count) + 1e-9f);
        report->rms_db = 20.0f * log10f(orms);
        report->peak_db = 20.0f * log10f(out_peak + 1e-9f);
        report->lufs_est = report->rms_db - 0.691f;
        report->sample_rate = sr;
        report->channels = 1;
        report->duration = (double)count / sr;
        report->viseme_count = 0;
    }

    int rc = write_wav_mono_f32_to_i16(out_path, y, count, sr);
    free(x);
    free(y);
    return rc;
}

/* Automatic Lip-Sync Analyzer:
 * Extracts per-frame RMS energy, zero-crossing rate (ZCR), and spectral tilt
 * to classify Spanish/English visemes: REST, A, E, I, O, U, MBP, FV */
int cf_audio_analyze_lipsync(const char *audio_path, int fps,
                             cf_viseme_frame_t *out_frames, int max_frames,
                             int *out_count, cf_audio_report_t *report) {
    if (!audio_path || !out_frames || !out_count || fps <= 0) return -1;
    const int sr = 16000;
    size_t count = 0;
    float *x = load_audio_mono_f32(audio_path, sr, &count);
    if (!x || count == 0) {
        free(x);
        return -1;
    }

    int hop = sr / fps;
    int total_frames = (int)(count / (size_t)hop);
    if (total_frames > max_frames) total_frames = max_frames;

    float max_rms = 0.001f;
    float *rms_arr = calloc((size_t)total_frames, sizeof(float));
    float *zcr_arr = calloc((size_t)total_frames, sizeof(float));
    float *hi_arr  = calloc((size_t)total_frames, sizeof(float));
    if (!rms_arr || !zcr_arr || !hi_arr) {
        free(x); free(rms_arr); free(zcr_arr); free(hi_arr);
        return -1;
    }

    for (int f = 0; f < total_frames; f++) {
        size_t start = (size_t)f * (size_t)hop;
        double sq = 0.0, hi = 0.0;
        int zc = 0;
        for (int i = 0; i < hop; i++) {
            float s = x[start + (size_t)i];
            sq += (double)s * (double)s;
            if (i > 0) {
                float p = x[start + (size_t)i - 1];
                if ((s >= 0 && p < 0) || (s < 0 && p >= 0)) zc++;
                float d = s - p;
                hi += (double)d * (double)d;
            }
        }
        float r = sqrtf((float)(sq / hop));
        rms_arr[f] = r;
        zcr_arr[f] = (float)zc / (float)hop;
        hi_arr[f] = sqrtf((float)(hi / hop)) / (r + 1e-5f);
        if (r > max_rms) max_rms = r;
    }

    for (int f = 0; f < total_frames; f++) {
        float en = clampf_a(rms_arr[f] / max_rms, 0.0f, 1.0f);
        float zcr = zcr_arr[f];
        float hi = hi_arr[f];
        cf_viseme_t v = CF_VIS_REST;
        float open = 0.0f;

        if (en < 0.09f) {
            v = CF_VIS_REST; open = 0.0f;
        } else if (zcr > 0.24f || hi > 0.72f) {
            v = CF_VIS_FV; open = en * 0.35f;
        } else if (en < 0.22f && zcr < 0.08f) {
            v = CF_VIS_MBP; open = 0.06f;
        } else if (en > 0.68f) {
            v = CF_VIS_A; open = clampf_a(en * 1.05f, 0.0f, 1.0f);
        } else if (hi > 0.42f) {
            v = zcr > 0.14f ? CF_VIS_I : CF_VIS_E;
            open = en * 0.65f;
        } else if (zcr < 0.09f) {
            v = CF_VIS_U; open = en * 0.48f;
        } else {
            v = CF_VIS_O; open = en * 0.75f;
        }

        out_frames[f].time = (double)f / (double)fps;
        out_frames[f].viseme = v;
        out_frames[f].energy = en;
        out_frames[f].openness = open;
    }

    *out_count = total_frames;
    if (report) {
        report->sample_rate = sr;
        report->channels = 1;
        report->duration = (double)count / sr;
        report->viseme_count = total_frames;
    }
    free(x); free(rms_arr); free(zcr_arr); free(hi_arr);
    return 0;
}

int cf_audio_mix_tracks(const cf_project_t *proj, const char *out_wav, int sample_rate) {
    if (!proj || !out_wav) return -1;
    size_t total = (size_t)(proj->duration * sample_rate);
    if (total == 0) total = (size_t)sample_rate;
    float *mix = calloc(total, sizeof(float));
    if (!mix) return -1;

    bool any_solo = false;
    for (int i = 0; i < proj->audio_count; i++) {
        if (proj->audio_tracks[i].solo) any_solo = true;
    }

    int loaded_any = 0;
    for (int i = 0; i < proj->audio_count; i++) {
        const cf_audio_track_t *tr = &proj->audio_tracks[i];
        if (tr->muted || (any_solo && !tr->solo) || !tr->file_path[0]) continue;
        size_t len = 0;
        float *samples = load_audio_mono_f32(tr->file_path, sample_rate, &len);
        if (!samples) continue;
        loaded_any = 1;
        size_t offset = (size_t)(tr->start_time * sample_rate);
        for (size_t s = 0; s < len && offset + s < total; s++) {
            float g = tr->volume;
            double lt = (double)s / sample_rate;
            if (tr->fade_in > 0.01f && lt < tr->fade_in) g *= (float)(lt / tr->fade_in);
            double rem = tr->duration - lt;
            if (tr->fade_out > 0.01f && rem < tr->fade_out) g *= (float)clampf_a((float)(rem / tr->fade_out), 0.0f, 1.0f);
            mix[offset + s] += samples[s] * g;
        }
        free(samples);
    }

    (void)loaded_any;
    for (size_t i = 0; i < total; i++) {
        mix[i] = clampf_a(mix[i], -0.99f, 0.99f);
    }
    int rc = write_wav_mono_f32_to_i16(out_wav, mix, total, sample_rate);
    free(mix);
    return rc;
}
