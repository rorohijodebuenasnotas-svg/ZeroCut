#include "cineforja.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static void parse_hex_rgb(const char *hex, float *r, float *g, float *b) {
    unsigned int rv = 20, gv = 24, bv = 34;
    if (hex && hex[0] == '#') hex++;
    if (hex && strlen(hex) >= 6) {
        sscanf(hex, "%02x%02x%02x", &rv, &gv, &bv);
    }
    /* Approximate sRGB -> linear light */
    *r = powf(rv / 255.0f, 2.2f);
    *g = powf(gv / 255.0f, 2.2f);
    *b = powf(bv / 255.0f, 2.2f);
}

const char *cf_viseme_name(cf_viseme_t v) {
    switch (v) {
        case CF_VIS_A:   return "A";
        case CF_VIS_E:   return "E";
        case CF_VIS_I:   return "I";
        case CF_VIS_O:   return "O";
        case CF_VIS_U:   return "U";
        case CF_VIS_MBP: return "MBP";
        case CF_VIS_FV:  return "FV";
        default:         return "REST";
    }
}

cf_image_t *cf_image_create(int w, int h) {
    if (w <= 0 || h <= 0) return NULL;
    cf_image_t *img = calloc(1, sizeof(cf_image_t));
    if (!img) return NULL;
    img->width = w;
    img->height = h;
    img->pixels = calloc((size_t)w * (size_t)h, sizeof(cf_pixel_f32_t));
    if (!img->pixels) {
        free(img);
        return NULL;
    }
    return img;
}

void cf_image_free(cf_image_t *img) {
    if (!img) return;
    free(img->pixels);
    free(img);
}

/* Decode any PNG/WebP/JPG/BMP into linear-light float32 RGBA via ffmpeg pipe.
 * Zero external C library dependencies required. */
cf_image_t *cf_image_load_via_ffmpeg(const char *path) {
    if (!path || !path[0]) return NULL;
    /* Probe dimensions first using ffprobe */
    char cmd[CF_MAX_PATH * 2];
    snprintf(cmd, sizeof(cmd),
             "ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0:s=x '%s' 2>/dev/null",
             path);
    FILE *fp = popen(cmd, "r");
    if (!fp) return NULL;
    int w = 0, h = 0;
    if (fscanf(fp, "%dx%d", &w, &h) != 2 || w <= 0 || h <= 0 || w > 8192 || h > 8192) {
        pclose(fp);
        return NULL;
    }
    pclose(fp);

    cf_image_t *img = cf_image_create(w, h);
    if (!img) return NULL;

    snprintf(cmd, sizeof(cmd),
             "ffmpeg -v error -i '%s' -frames:v 1 -f rawvideo -pix_fmt rgba - 2>/dev/null",
             path);
    fp = popen(cmd, "r");
    if (!fp) {
        cf_image_free(img);
        return NULL;
    }
    size_t total = (size_t)w * (size_t)h;
    unsigned char *row = malloc((size_t)w * 4);
    if (!row) {
        pclose(fp);
        cf_image_free(img);
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        size_t got = fread(row, 1, (size_t)w * 4, fp);
        if (got < (size_t)w * 4) break;
        for (int x = 0; x < w; x++) {
            cf_pixel_f32_t *p = &img->pixels[(size_t)y * (size_t)w + (size_t)x];
            p->r = powf(row[x * 4 + 0] / 255.0f, 2.2f);
            p->g = powf(row[x * 4 + 1] / 255.0f, 2.2f);
            p->b = powf(row[x * 4 + 2] / 255.0f, 2.2f);
            p->a = row[x * 4 + 3] / 255.0f;
        }
    }
    (void)total;
    free(row);
    pclose(fp);
    return img;
}

int cf_image_write_ppm16(const cf_image_t *img, const char *path) {
    if (!img || !path) return -1;
    FILE *fp = fopen(path, "wb");
    if (!fp) return -1;
    fprintf(fp, "P6\n%d %d\n65535\n", img->width, img->height);
    size_t n = (size_t)img->width * (size_t)img->height;
    unsigned char *buf = malloc((size_t)img->width * 6);
    if (!buf) {
        fclose(fp);
        return -1;
    }
    for (int y = 0; y < img->height; y++) {
        for (int x = 0; x < img->width; x++) {
            const cf_pixel_f32_t *p = &img->pixels[(size_t)y * (size_t)img->width + (size_t)x];
            /* Simple linear -> sRGB 16-bit write */
            float r = powf(clampf(p->r, 0.0f, 1.0f), 1.0f / 2.2f);
            float g = powf(clampf(p->g, 0.0f, 1.0f), 1.0f / 2.2f);
            float b = powf(clampf(p->b, 0.0f, 1.0f), 1.0f / 2.2f);
            uint16_t ri = (uint16_t)(r * 65535.0f + 0.5f);
            uint16_t gi = (uint16_t)(g * 65535.0f + 0.5f);
            uint16_t bi = (uint16_t)(b * 65535.0f + 0.5f);
            buf[x * 6 + 0] = (unsigned char)(ri >> 8);
            buf[x * 6 + 1] = (unsigned char)(ri & 0xFF);
            buf[x * 6 + 2] = (unsigned char)(gi >> 8);
            buf[x * 6 + 3] = (unsigned char)(gi & 0xFF);
            buf[x * 6 + 4] = (unsigned char)(bi >> 8);
            buf[x * 6 + 5] = (unsigned char)(bi & 0xFF);
        }
        fwrite(buf, 1, (size_t)img->width * 6, fp);
    }
    (void)n;
    free(buf);
    fclose(fp);
    return 0;
}

/* ---- Project defaults & formats ---- */

void cf_project_set_format(cf_project_t *proj, const char *fmt_name, int is_4k) {
    if (!proj || !fmt_name) return;
    if (strcmp(fmt_name, "9:16") == 0) {
        proj->width  = is_4k ? 2160 : 1080;
        proj->height = is_4k ? 3840 : 1920;
    } else if (strcmp(fmt_name, "1:1") == 0) {
        proj->width  = is_4k ? 2160 : 1080;
        proj->height = is_4k ? 2160 : 1080;
    } else if (strcmp(fmt_name, "4:5") == 0) {
        proj->width  = is_4k ? 2160 : 1080;
        proj->height = is_4k ? 2700 : 1350;
    } else if (strcmp(fmt_name, "21:9") == 0) {
        proj->width  = is_4k ? 3840 : 2560;
        proj->height = is_4k ? 1646 : 1080;
    } else if (strcmp(fmt_name, "4:3") == 0) {
        proj->width  = is_4k ? 2880 : 1440;
        proj->height = is_4k ? 2160 : 1080;
    } else {
        proj->width  = is_4k ? 3840 : 1920;
        proj->height = is_4k ? 2160 : 1080;
    }
}

static void init_default_vfx(cf_vfx_t *v) {
    memset(v, 0, sizeof(*v));
    v->contrast = 1.0f;
    v->saturation = 1.0f;
    v->hdr_gain = 1.0f;
}

void cf_project_init_default(cf_project_t *proj) {
    memset(proj, 0, sizeof(*proj));
    snprintf(proj->title, sizeof(proj->title), "Nuevo Proyecto");
    proj->width = 3840;
    proj->height = 2160;
    proj->fps = 30;
    proj->duration = 12.0;
    proj->hdr_mode = CF_HDR_PQ;
    proj->bit_depth = 10;
    proj->max_cll = 1000;
    proj->max_fall = 400;
    proj->gpu_backend = CF_GPU_AUTO;
    snprintf(proj->dri_device, sizeof(proj->dri_device), "/dev/dri/renderD128");

    /* Fondo por defecto: negro con blanco (proyecto vacio, sin nada ya puesto) */
    proj->bg.preset = CF_BG_STUDIO_DARK;
    snprintf(proj->bg.color_hex_a, sizeof(proj->bg.color_hex_a), "#000000");
    snprintf(proj->bg.color_hex_b, sizeof(proj->bg.color_hex_b), "#ffffff");
    proj->bg.speed = 1.0f;
    proj->bg.intensity = 1.0f;
    proj->bg.hdr_peak = 1.35f;

    /* Sin clips ni pistas precargadas: el usuario o la IA suben/agregan material */
    proj->clip_count = 0;
    proj->audio_count = 0;
    proj->viseme_count = 0;
}

void cf_project_free(cf_project_t *proj) {
    if (!proj) return;
    for (int i = 0; i < proj->clip_count; i++) {
        if (proj->clips[i].cached_img) {
            cf_image_free(proj->clips[i].cached_img);
            proj->clips[i].cached_img = NULL;
        }
    }
}

/* ---- Easing & Motion Paths ---- */

float cf_apply_easing(cf_easing_t easing, float t) {
    t = clampf(t, 0.0f, 1.0f);
    switch (easing) {
        case CF_EASE_IN:     return t * t * t;
        case CF_EASE_OUT: {
            float u = 1.0f - t;
            return 1.0f - u * u * u;
        }
        case CF_EASE_IN_OUT:
            return t < 0.5f ? 4.0f * t * t * t : 1.0f - powf(-2.0f * t + 2.0f, 3.0f) / 2.0f;
        case CF_EASE_BOUNCE: {
            float n1 = 7.5625f, d1 = 2.75f;
            if (t < 1.0f / d1) return n1 * t * t;
            if (t < 2.0f / d1) { t -= 1.5f / d1; return n1 * t * t + 0.75f; }
            if (t < 2.5f / d1) { t -= 2.25f / d1; return n1 * t * t + 0.9375f; }
            t -= 2.625f / d1;
            return n1 * t * t + 0.984375f;
        }
        case CF_EASE_SPRING:
            return 1.0f - cosf(t * (float)M_PI * 4.5f) * expf(-t * 6.0f);
        default:
            return t;
    }
}

static cf_vec2_t catmull_rom(cf_vec2_t p0, cf_vec2_t p1, cf_vec2_t p2, cf_vec2_t p3, float t) {
    float t2 = t * t;
    float t3 = t2 * t;
    cf_vec2_t out;
    out.x = 0.5f * ((2.0f * p1.x) +
                    (-p0.x + p2.x) * t +
                    (2.0f * p0.x - 5.0f * p1.x + 4.0f * p2.x - p3.x) * t2 +
                    (-p0.x + 3.0f * p1.x - 3.0f * p2.x + p3.x) * t3);
    out.y = 0.5f * ((2.0f * p1.y) +
                    (-p0.y + p2.y) * t +
                    (2.0f * p0.y - 5.0f * p1.y + 4.0f * p2.y - p3.y) * t2 +
                    (-p0.y + 3.0f * p1.y - 3.0f * p2.y + p3.y) * t3);
    return out;
}

cf_vec2_t cf_eval_path(const cf_clip_t *clip, double local_t, float *out_angle_deg) {
    if (!clip || clip->path_count == 0) {
        if (out_angle_deg) *out_angle_deg = 0.0f;
        return (cf_vec2_t){clip ? clip->x : 0.5f, clip ? clip->y : 0.5f};
    }
    if (clip->path_count == 1) {
        if (out_angle_deg) *out_angle_deg = 0.0f;
        return clip->path[0];
    }
    double dur = clip->duration > 0.001 ? clip->duration : 1.0;
    double raw = (local_t / dur) * (double)(clip->path_speed > 0.01f ? clip->path_speed : 1.0f);
    if (clip->path_pingpong) {
        double m = fmod(raw, 2.0);
        if (m < 0.0) m += 2.0;
        raw = m > 1.0 ? 2.0 - m : m;
    } else if (clip->path_loop) {
        raw = fmod(raw, 1.0);
        if (raw < 0.0) raw += 1.0;
    } else {
        raw = clampf((float)raw, 0.0f, 1.0f);
    }

    float u = cf_apply_easing(clip->path_easing, (float)raw);
    int segs = clip->path_count - 1;
    float scaled = u * (float)segs;
    int idx = (int)floorf(scaled);
    if (idx >= segs) idx = segs - 1;
    if (idx < 0) idx = 0;
    float lt = scaled - (float)idx;

    cf_vec2_t p0 = clip->path[idx > 0 ? idx - 1 : 0];
    cf_vec2_t p1 = clip->path[idx];
    cf_vec2_t p2 = clip->path[idx + 1];
    cf_vec2_t p3 = clip->path[idx + 2 < clip->path_count ? idx + 2 : clip->path_count - 1];
    cf_vec2_t cur = catmull_rom(p0, p1, p2, p3, lt);

    if (out_angle_deg) {
        float lt2 = clampf(lt + 0.01f, 0.0f, 1.0f);
        cf_vec2_t nxt = catmull_rom(p0, p1, p2, p3, lt2);
        *out_angle_deg = (float)(atan2(nxt.y - cur.y, nxt.x - cur.x) * 180.0 / M_PI);
    }
    return cur;
}

cf_viseme_t cf_sample_viseme(const cf_project_t *proj, double t, float *out_openness) {
    if (!proj || proj->viseme_count <= 0) {
        if (out_openness) *out_openness = 0.0f;
        return CF_VIS_REST;
    }
    int best = 0;
    double best_d = fabs(proj->visemes[0].time - t);
    for (int i = 1; i < proj->viseme_count; i++) {
        double d = fabs(proj->visemes[i].time - t);
        if (d < best_d) {
            best_d = d;
            best = i;
        }
    }
    if (out_openness) *out_openness = proj->visemes[best].openness;
    return proj->visemes[best].viseme;
}

void cf_eval_clip_transform(const cf_clip_t *clip, double local_t,
                            float *x, float *y, float *scale, float *rot, float *opacity) {
    *x = clip->x;
    *y = clip->y;
    *scale = clip->scale;
    *rot = clip->rotation;
    *opacity = clip->opacity;

    if (clip->kf_count > 0) {
        if (local_t <= clip->keyframes[0].time) {
            const cf_keyframe_t *k = &clip->keyframes[0];
            *x = k->x; *y = k->y; *scale = k->scale; *rot = k->rotation; *opacity = k->opacity;
        } else if (local_t >= clip->keyframes[clip->kf_count - 1].time) {
            const cf_keyframe_t *k = &clip->keyframes[clip->kf_count - 1];
            *x = k->x; *y = k->y; *scale = k->scale; *rot = k->rotation; *opacity = k->opacity;
        } else {
            for (int i = 0; i < clip->kf_count - 1; i++) {
                const cf_keyframe_t *a = &clip->keyframes[i];
                const cf_keyframe_t *b = &clip->keyframes[i + 1];
                if (local_t >= a->time && local_t <= b->time) {
                    float span = (float)(b->time - a->time);
                    float f = span > 0.0001f ? (float)(local_t - a->time) / span : 0.0f;
                    f = cf_apply_easing(b->easing, f);
                    *x = a->x + (b->x - a->x) * f;
                    *y = a->y + (b->y - a->y) * f;
                    *scale = a->scale + (b->scale - a->scale) * f;
                    *rot = a->rotation + (b->rotation - a->rotation) * f;
                    *opacity = a->opacity + (b->opacity - a->opacity) * f;
                    break;
                }
            }
        }
    }

    if (clip->path_enabled && clip->path_count >= 2) {
        float ang = 0.0f;
        cf_vec2_t p = cf_eval_path(clip, local_t, &ang);
        *x = p.x;
        *y = p.y;
        if (clip->path_auto_orient) {
            *rot += ang;
        }
    }

    if (clip->vfx.shake > 0.001f) {
        float s = clip->vfx.shake * 0.025f;
        *x += sinf((float)local_t * 47.0f) * s;
        *y += cosf((float)local_t * 53.0f) * s;
    }
}

/* ---- Procedural Animated Backgrounds (matches HTML Canvas shaders!) ---- */

void cf_render_background(const cf_bg_config_t *bg, double t, cf_image_t *dst) {
    if (!bg || !dst) return;
    float ar, ag, ab, br, bgc, bb;
    parse_hex_rgb(bg->color_hex_a, &ar, &ag, &ab);
    parse_hex_rgb(bg->color_hex_b, &br, &bgc, &bb);
    float tt = (float)(t * bg->speed);
    float inten = clampf(bg->intensity, 0.1f, 3.0f);
    float peak = clampf(bg->hdr_peak, 0.8f, 4.0f);
    int w = dst->width, h = dst->height;

    for (int y = 0; y < h; y++) {
        float v = (float)y / (float)(h > 1 ? h - 1 : 1);
        for (int x = 0; x < w; x++) {
            float u = (float)x / (float)(w > 1 ? w - 1 : 1);
            float dx = u - 0.5f, dy = v - 0.5f;
            float r = ar, g = ag, b = ab;

            switch (bg->preset) {
                case CF_BG_AURORA_WAVES: {
                    float wave = 0.5f + 0.5f * sinf(u * 6.0f + tt * 0.9f + sinf(v * 4.0f - tt * 0.6f) * 1.4f);
                    float band = expf(-powf((v - 0.45f - 0.16f * sinf(u * 4.5f + tt * 0.7f)), 2.0f) * 14.0f);
                    float k = clampf((wave * 0.35f + band * 0.85f) * inten, 0.0f, 1.5f);
                    r = ar + (br * peak - ar) * k;
                    g = ag + (bgc * peak - ag) * k;
                    b = ab + (bb * peak - ab) * k;
                    break;
                }
                case CF_BG_COSMIC_NEBULA: {
                    float d1 = sqrtf((u - 0.35f - 0.1f * sinf(tt * 0.4f)) * (u - 0.35f - 0.1f * sinf(tt * 0.4f)) +
                                     (v - 0.4f) * (v - 0.4f));
                    float d2 = sqrtf((u - 0.68f + 0.1f * cosf(tt * 0.35f)) * (u - 0.68f + 0.1f * cosf(tt * 0.35f)) +
                                     (v - 0.58f) * (v - 0.58f));
                    float glow = (expf(-d1 * 4.2f) + 0.85f * expf(-d2 * 3.8f)) * inten;
                    r = ar * 0.6f + br * glow * peak;
                    g = ag * 0.6f + bgc * glow * peak * 0.75f;
                    b = ab * 0.9f + bb * glow * peak * 1.15f;
                    break;
                }
                case CF_BG_CINEMA_GRID: {
                    float horizon = 0.48f;
                    r = ar * (1.0f - v * 0.4f);
                    g = ag * (1.0f - v * 0.4f);
                    b = ab * (1.0f - v * 0.4f);
                    if (v > horizon) {
                        float depth = (v - horizon) / (1.0f - horizon);
                        float gx = (u - 0.5f) / (depth + 0.08f);
                        float gz = 1.0f / (depth + 0.04f) + tt * 2.5f;
                        float lx = fabsf(sinf(gx * 2.2f));
                        float lz = fabsf(sinf(gz * 1.4f));
                        if (lx < 0.05f || lz < 0.06f) {
                            float line = depth * inten * peak;
                            r += br * line;
                            g += bgc * line;
                            b += bb * line;
                        }
                    }
                    break;
                }
                case CF_BG_GEO_TUNNEL: {
                    float dist = sqrtf(dx * dx + dy * dy) + 0.02f;
                    float ang = atan2f(dy, dx);
                    float ring = 0.5f + 0.5f * sinf(1.2f / dist - tt * 3.0f + sinf(ang * 6.0f) * 0.35f);
                    float m = powf(ring, 3.0f) * inten;
                    r = ar + (br * peak - ar) * m;
                    g = ag + (bgc * peak - ag) * m;
                    b = ab + (bb * peak - ab) * m;
                    break;
                }
                case CF_BG_GOLD_PARTICLES:
                case CF_BG_BOKEH_RAIN: {
                    float m = 0.15f + 0.12f * (1.0f - v);
                    r = ar + br * m * inten;
                    g = ag + bgc * m * inten;
                    b = ab + bb * m * inten;
                    break;
                }
                case CF_BG_LIVING_GRAD: {
                    float s = 0.5f + 0.5f * sinf(u * 2.4f + v * 1.8f + tt * 0.9f);
                    float k = clampf(s * inten, 0.0f, 1.3f);
                    r = ar + (br - ar) * k;
                    g = ag + (bgc - ag) * k;
                    b = ab + (bb - ab) * k;
                    break;
                }
                case CF_BG_STUDIO_DARK:
                default: {
                    float vig = clampf(1.0f - (dx * dx + dy * dy) * 2.4f, 0.05f, 1.0f);
                    r = ar * vig + 0.015f;
                    g = ag * vig + 0.016f;
                    b = ab * vig + 0.020f;
                    break;
                }
            }
            cf_pixel_f32_t *px = &dst->pixels[(size_t)y * (size_t)w + (size_t)x];
            px->r = r;
            px->g = g;
            px->b = b;
            px->a = 1.0f;
        }
    }

    /* Overlay bokeh / gold particles in O(N) */
    if (bg->preset == CF_BG_GOLD_PARTICLES || bg->preset == CF_BG_BOKEH_RAIN) {
        int count = 42;
        for (int i = 0; i < count; i++) {
            float seed = (float)i * 19.37f;
            float cx = fmodf(fabsf(sinf(seed * 1.13f)) + tt * 0.02f * (0.3f + fmodf(seed, 0.7f)), 1.0f);
            float cy = bg->preset == CF_BG_BOKEH_RAIN
                ? fmodf(fabsf(cosf(seed * 0.77f)) + tt * 0.08f * (0.4f + fmodf(seed, 0.6f)), 1.0f)
                : fmodf(fabsf(cosf(seed * 0.77f)) + 1.0f - fmodf(tt * 0.05f * (0.4f + fmodf(seed, 0.6f)), 1.0f), 1.0f);
            float rad = (bg->preset == CF_BG_BOKEH_RAIN ? 0.032f : 0.011f) * (0.5f + fmodf(seed, 1.0f));
            int px0 = (int)((cx - rad) * w), px1 = (int)((cx + rad) * w);
            int py0 = (int)((cy - rad) * h), py1 = (int)((cy + rad) * h);
            if (px0 < 0) px0 = 0;
            if (py0 < 0) py0 = 0;
            if (px1 >= w) px1 = w - 1;
            if (py1 >= h) py1 = h - 1;
            for (int y = py0; y <= py1; y++) {
                float dy = (float)y / h - cy;
                for (int x = px0; x <= px1; x++) {
                    float dx = (float)x / w - cx;
                    float d = sqrtf(dx * dx + dy * dy) / rad;
                    if (d < 1.0f) {
                        float fall = (1.0f - d * d) * 0.45f * inten;
                        cf_pixel_f32_t *p = &dst->pixels[(size_t)y * (size_t)w + (size_t)x];
                        p->r += br * fall * peak;
                        p->g += bgc * fall * peak;
                        p->b += bb * fall * peak;
                    }
                }
            }
        }
    }
}

/* ---- Procedural Built-in Sprites for Headless C Renders ---- */

static cf_pixel_f32_t sample_builtin_sprite(int sprite_type, float u, float v, float mouth_open) {
    float dx = u - 0.5f, dy = v - 0.5f;
    float d = sqrtf(dx * dx + dy * dy);
    cf_pixel_f32_t out = {0, 0, 0, 0};

    if (sprite_type == 1) {
        /* Stylized studio avatar with animated lip-sync mouth */
        if (d < 0.42f) {
            out.r = 0.08f; out.g = 0.11f; out.b = 0.16f; out.a = 1.0f;
            if (d > 0.38f) {
                out.r = 0.90f; out.g = 0.46f; out.b = 0.12f;
            }
            /* Eyes */
            float le = sqrtf((u - 0.36f) * (u - 0.36f) + (v - 0.38f) * (v - 0.38f));
            float re = sqrtf((u - 0.64f) * (u - 0.64f) + (v - 0.38f) * (v - 0.38f));
            if (le < 0.05f || re < 0.05f) {
                out.r = 0.95f; out.g = 0.95f; out.b = 0.98f;
            }
            /* Mouth (opens dynamically with lip-sync viseme) */
            float mh = 0.015f + mouth_open * 0.075f;
            float mw = 0.11f;
            float mx = (u - 0.5f) / mw;
            float my = (v - 0.62f) / mh;
            if (mx * mx + my * my < 1.0f) {
                out.r = 0.92f; out.g = 0.35f; out.b = 0.25f;
            }
        }
    } else if (sprite_type == 3) {
        /* HDR Prism Badge */
        float adx = fabsf(dx), ady = fabsf(dy);
        if (adx + ady < 0.38f) {
            float k = 1.0f - (adx + ady) / 0.38f;
            out.r = 0.95f * (0.6f + k * 0.8f);
            out.g = 0.55f * (0.5f + k * 0.9f);
            out.b = 0.18f + k * 0.9f;
            out.a = 0.92f;
        }
    } else {
        /* Rounded cinema plate */
        if (fabsf(dx) < 0.42f && fabsf(dy) < 0.26f) {
            out.r = 0.92f; out.g = 0.56f; out.b = 0.18f; out.a = 0.95f;
        }
    }
    return out;
}

static float calc_transition_alpha(cf_transition_t tr, float p) {
    p = clampf(p, 0.0f, 1.0f);
    switch (tr) {
        case CF_TRANS_DISSOLVE:
        case CF_TRANS_FADE_BLK:
        case CF_TRANS_FLASH_HDR:
            return cf_apply_easing(CF_EASE_IN_OUT, p);
        default:
            return 1.0f;
    }
}

static void blend_pixel(cf_pixel_f32_t *dst, cf_pixel_f32_t src, cf_blend_t mode, float alpha) {
    float a = clampf(src.a * alpha, 0.0f, 1.0f);
    if (a <= 0.0001f) return;
    float r = src.r, g = src.g, b = src.b;
    if (mode == CF_BLEND_SCREEN) {
        r = 1.0f - (1.0f - dst->r) * (1.0f - clampf(r, 0.0f, 1.0f));
        g = 1.0f - (1.0f - dst->g) * (1.0f - clampf(g, 0.0f, 1.0f));
        b = 1.0f - (1.0f - dst->b) * (1.0f - clampf(b, 0.0f, 1.0f));
    } else if (mode == CF_BLEND_MULTIPLY) {
        r = dst->r * r; g = dst->g * g; b = dst->b * b;
    } else if (mode == CF_BLEND_ADD) {
        r = dst->r + r; g = dst->g + g; b = dst->b + b;
    } else if (mode == CF_BLEND_OVERLAY) {
        r = dst->r < 0.5f ? 2.0f * dst->r * r : 1.0f - 2.0f * (1.0f - dst->r) * (1.0f - r);
        g = dst->g < 0.5f ? 2.0f * dst->g * g : 1.0f - 2.0f * (1.0f - dst->g) * (1.0f - g);
        b = dst->b < 0.5f ? 2.0f * dst->b * b : 1.0f - 2.0f * (1.0f - dst->b) * (1.0f - b);
    }
    dst->r = dst->r * (1.0f - a) + r * a;
    dst->g = dst->g * (1.0f - a) + g * a;
    dst->b = dst->b * (1.0f - a) + b * a;
}

void cf_render_frame(cf_project_t *proj, double t, cf_image_t *dst) {
    if (!proj || !dst) return;
    cf_render_background(&proj->bg, t, dst);

    float mouth_open = 0.0f;
    (void)cf_sample_viseme(proj, t, &mouth_open);

    int w = dst->width, h = dst->height;
    float base_sz = (float)(w < h ? w : h) * 0.36f;

    for (int i = 0; i < proj->clip_count; i++) {
        cf_clip_t *c = &proj->clips[i];
        if (!c->visible) continue;
        if (t < c->start_time || t > c->start_time + c->duration) continue;

        double local_t = t - c->start_time;
        float cx, cy, sc, rot, op;
        cf_eval_clip_transform(c, local_t, &cx, &cy, &sc, &rot, &op);

        /* Transition envelope */
        float tr_alpha = 1.0f;
        float wipe_in = 1.0f;
        cf_transition_t active_tr = CF_TRANS_NONE;
        if (c->trans_in != CF_TRANS_NONE && local_t < c->trans_in_dur && c->trans_in_dur > 0.01) {
            float p = (float)(local_t / c->trans_in_dur);
            active_tr = c->trans_in;
            wipe_in = p;
            tr_alpha *= calc_transition_alpha(active_tr, p);
            if (active_tr == CF_TRANS_ZOOM) sc *= (0.35f + 0.65f * cf_apply_easing(CF_EASE_OUT, p));
        }
        double rem = c->duration - local_t;
        if (c->trans_out != CF_TRANS_NONE && rem < c->trans_out_dur && c->trans_out_dur > 0.01) {
            float p = (float)(rem / c->trans_out_dur);
            tr_alpha *= calc_transition_alpha(c->trans_out, p);
        }

        /* Lazy load PNG if specified */
        if (c->png_path[0] && !c->cached_img) {
            c->cached_img = cf_image_load_via_ffmpeg(c->png_path);
        }

        float sprite_w = base_sz * sc;
        float sprite_h = base_sz * sc;
        if (c->cached_img && c->cached_img->height > 0) {
            float asp = (float)c->cached_img->width / (float)c->cached_img->height;
            if (asp >= 1.0f) sprite_h = sprite_w / asp;
            else sprite_w = sprite_h * asp;
        }

        float rad = (float)(-rot * M_PI / 180.0);
        float cs = cosf(rad), sn = sinf(rad);
        float half_d = sqrtf(sprite_w * sprite_w + sprite_h * sprite_h) * 0.55f;
        int x0 = (int)(cx * w - half_d), x1 = (int)(cx * w + half_d);
        int y0 = (int)(cy * h - half_d), y1 = (int)(cy * h + half_d);
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= w) x1 = w - 1;
        if (y1 >= h) y1 = h - 1;

        for (int y = y0; y <= y1; y++) {
            float py = (float)y - cy * h;
            for (int x = x0; x <= x1; x++) {
                float px = (float)x - cx * w;
                /* Wipe/Iris masks */
                if (active_tr == CF_TRANS_WIPE_L && (float)x / w > wipe_in) continue;
                if (active_tr == CF_TRANS_WIPE_R && 1.0f - (float)x / w > wipe_in) continue;
                if (active_tr == CF_TRANS_IRIS) {
                    float dist_n = sqrtf(px * px + py * py) / (half_d + 1.0f);
                    if (dist_n > wipe_in) continue;
                }

                float lx = px * cs - py * sn;
                float ly = px * sn + py * cs;
                float u = lx / sprite_w + 0.5f;
                float v = ly / sprite_h + 0.5f;
                if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) continue;

                cf_pixel_f32_t sample;
                if (c->cached_img) {
                    int sx = (int)(u * (c->cached_img->width - 1));
                    int sy = (int)(v * (c->cached_img->height - 1));
                    sample = c->cached_img->pixels[(size_t)sy * (size_t)c->cached_img->width + (size_t)sx];
                } else {
                    float mo = c->lipsync_enabled ? mouth_open : 0.0f;
                    sample = sample_builtin_sprite(c->sprite_type, u, v, mo);
                }
                if (sample.a <= 0.001f) continue;

                /* Per-clip VFX grade */
                float gain = c->vfx.hdr_gain > 0.01f ? c->vfx.hdr_gain : 1.0f;
                sample.r = clampf((sample.r - 0.5f) * c->vfx.contrast + 0.5f + c->vfx.brightness, 0.0f, 8.0f) * gain;
                sample.g = clampf((sample.g - 0.5f) * c->vfx.contrast + 0.5f + c->vfx.brightness, 0.0f, 8.0f) * gain;
                sample.b = clampf((sample.b - 0.5f) * c->vfx.contrast + 0.5f + c->vfx.brightness, 0.0f, 8.0f) * gain;
                float luma = 0.2126f * sample.r + 0.7152f * sample.g + 0.0722f * sample.b;
                sample.r = clampf(luma + (sample.r - luma) * c->vfx.saturation, 0.0f, 8.0f);
                sample.g = clampf(luma + (sample.g - luma) * c->vfx.saturation, 0.0f, 8.0f);
                sample.b = clampf(luma + (sample.b - luma) * c->vfx.saturation, 0.0f, 8.0f);

                blend_pixel(&dst->pixels[(size_t)y * (size_t)w + (size_t)x], sample, c->blend, op * tr_alpha);
            }
        }
    }
}

/* ---- Lightweight JSON serialization & AI command parser (zero web libs!) ---- */

size_t cf_project_to_json(const cf_project_t *proj, char *buf, size_t cap) {
    if (!proj || !buf || cap == 0) return 0;
    size_t n = 0;
    const char *hdr = proj->hdr_mode == CF_HDR_PQ ? "pq" : (proj->hdr_mode == CF_HDR_HLG ? "hlg" : "sdr");
    n += (size_t)snprintf(buf + n, cap - n,
        "{\"title\":\"%s\",\"width\":%d,\"height\":%d,\"fps\":%d,\"duration\":%.2f,"
        "\"hdr\":\"%s\",\"bitDepth\":%d,\"maxCLL\":%d,\"maxFALL\":%d,"
        "\"bg\":{\"preset\":%d,\"colorA\":\"%s\",\"colorB\":\"%s\",\"speed\":%.2f,\"intensity\":%.2f},"
        "\"clips\":[",
        proj->title, proj->width, proj->height, proj->fps, proj->duration,
        hdr, proj->bit_depth, proj->max_cll, proj->max_fall,
        (int)proj->bg.preset, proj->bg.color_hex_a, proj->bg.color_hex_b,
        proj->bg.speed, proj->bg.intensity);

    for (int i = 0; i < proj->clip_count && n + 512 < cap; i++) {
        const cf_clip_t *c = &proj->clips[i];
        n += (size_t)snprintf(buf + n, cap - n,
            "%s{\"id\":\"%s\",\"name\":\"%s\",\"pngPath\":\"%s\",\"track\":%d,"
            "\"start\":%.2f,\"duration\":%.2f,\"visible\":%s,"
            "\"x\":%.3f,\"y\":%.3f,\"scale\":%.3f,\"rotation\":%.2f,\"opacity\":%.3f,"
            "\"pathEnabled\":%s,\"pathPoints\":%d,\"lipsync\":%s}",
            i > 0 ? "," : "", c->id, c->name, c->png_path, c->track,
            c->start_time, c->duration, c->visible ? "true" : "false",
            c->x, c->y, c->scale, c->rotation, c->opacity,
            c->path_enabled ? "true" : "false", c->path_count,
            c->lipsync_enabled ? "true" : "false");
    }
    const char *gpu = proj->gpu_backend == CF_GPU_ARC_VAAPI          ? "arc-vaapi"
                    : proj->gpu_backend == CF_GPU_ARC_QSV            ? "arc-qsv"
                    : proj->gpu_backend == CF_GPU_AMD_VAAPI          ? "amd-vaapi"
                    : proj->gpu_backend == CF_GPU_AMD_AMF            ? "amd-amf"
                    : proj->gpu_backend == CF_GPU_NVIDIA_NVENC       ? "nvidia-nvenc"
                    : proj->gpu_backend == CF_GPU_ANDROID_SNAPDRAGON ? "android-snapdragon"
                    : proj->gpu_backend == CF_GPU_ANDROID_MEDIATEK   ? "android-mediatek"
                    : proj->gpu_backend == CF_GPU_ANDROID_UNISOC     ? "android-unisoc"
                    : proj->gpu_backend == CF_GPU_ANDROID_KIRIN      ? "android-kirin"
                    : proj->gpu_backend == CF_GPU_ANDROID_EXYNOS     ? "android-exynos"
                    : proj->gpu_backend == CF_GPU_ANDROID_TENSOR     ? "android-tensor"
                    : proj->gpu_backend == CF_GPU_ANDROID_ROCKCHIP   ? "android-rockchip"
                    : proj->gpu_backend == CF_GPU_ANDROID_MEDIACODEC ? "android-mediacodec"
                    : proj->gpu_backend == CF_GPU_CPU                ? "cpu" : "auto";
    n += (size_t)snprintf(buf + n, cap - n,
        "],\"audioTracks\":%d,\"visemes\":%d,\"gpu\":\"%s\",\"driDevice\":\"%s\",\"engine\":\"CineForja-C11\",\"webDeps\":0}",
        proj->audio_count, proj->viseme_count, gpu,
        proj->dri_device[0] ? proj->dri_device : "/dev/dri/renderD128");
    return n;
}

int cf_project_save_json(const cf_project_t *proj, const char *path) {
    char *buf = malloc(131072);
    if (!buf) return -1;
    size_t len = cf_project_to_json(proj, buf, 131072);
    FILE *fp = fopen(path, "wb");
    if (!fp) { free(buf); return -1; }
    fwrite(buf, 1, len, fp);
    fclose(fp);
    free(buf);
    return 0;
}

static bool extract_json_str(const char *json, const char *key, char *out, size_t out_cap) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    if (*p != '"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < out_cap) {
        if (*p == '\\' && *(p + 1)) p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static bool extract_json_num(const char *json, const char *key, double *out) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p && (*p == ' ' || *p == '\t' || *p == ':')) p++;
    char *end = NULL;
    double v = strtod(p, &end);
    if (end == p) return false;
    *out = v;
    return true;
}

int cf_project_load_json(cf_project_t *proj, const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return -1;
    char *buf = calloc(1, 131072);
    if (!buf) { fclose(fp); return -1; }
    fread(buf, 1, 131071, fp);
    fclose(fp);

    cf_project_init_default(proj);
    double num = 0;
    char str[128];
    if (extract_json_str(buf, "title", str, sizeof(str))) snprintf(proj->title, sizeof(proj->title), "%s", str);
    if (extract_json_num(buf, "width", &num) && num >= 320) proj->width = (int)num;
    if (extract_json_num(buf, "height", &num) && num >= 240) proj->height = (int)num;
    if (extract_json_num(buf, "fps", &num) && num >= 10) proj->fps = (int)num;
    if (extract_json_num(buf, "duration", &num) && num >= 0.5) proj->duration = num;
    if (extract_json_str(buf, "hdr", str, sizeof(str))) {
        if (strcmp(str, "pq") == 0) proj->hdr_mode = CF_HDR_PQ;
        else if (strcmp(str, "hlg") == 0) proj->hdr_mode = CF_HDR_HLG;
        else proj->hdr_mode = CF_HDR_SDR;
    }
    free(buf);
    return 0;
}

int cf_project_apply_command(cf_project_t *proj, const char *json_cmd, char *reply, size_t reply_cap) {
    if (!proj || !json_cmd || !reply) return -1;
    char op[64] = {0};
    if (!extract_json_str(json_cmd, "op", op, sizeof(op))) {
        snprintf(reply, reply_cap, "{\"ok\":false,\"error\":\"Falta campo op\"}");
        return -1;
    }
    if (strcmp(op, "set_format") == 0) {
        char fmt[32] = "16:9";
        double is4k = 1;
        extract_json_str(json_cmd, "format", fmt, sizeof(fmt));
        extract_json_num(json_cmd, "is4k", &is4k);
        cf_project_set_format(proj, fmt, (int)is4k);
        snprintf(reply, reply_cap, "{\"ok\":true,\"width\":%d,\"height\":%d}", proj->width, proj->height);
        return 0;
    }
    if (strcmp(op, "set_bg") == 0) {
        double preset = 0, speed = proj->bg.speed, inten = proj->bg.intensity;
        if (extract_json_num(json_cmd, "preset", &preset))
            proj->bg.preset = (cf_bg_preset_t)clampf((float)preset, 0, 7);
        if (extract_json_num(json_cmd, "speed", &speed)) proj->bg.speed = (float)speed;
        if (extract_json_num(json_cmd, "intensity", &inten)) proj->bg.intensity = (float)inten;
        extract_json_str(json_cmd, "colorA", proj->bg.color_hex_a, sizeof(proj->bg.color_hex_a));
        extract_json_str(json_cmd, "colorB", proj->bg.color_hex_b, sizeof(proj->bg.color_hex_b));
        snprintf(reply, reply_cap, "{\"ok\":true,\"preset\":%d}", (int)proj->bg.preset);
        return 0;
    }
    if (strcmp(op, "set_hdr") == 0) {
        char mode[16] = "pq";
        extract_json_str(json_cmd, "mode", mode, sizeof(mode));
        if (strcmp(mode, "pq") == 0) proj->hdr_mode = CF_HDR_PQ;
        else if (strcmp(mode, "hlg") == 0) proj->hdr_mode = CF_HDR_HLG;
        else proj->hdr_mode = CF_HDR_SDR;
        proj->bit_depth = proj->hdr_mode == CF_HDR_SDR ? 8 : 10;
        snprintf(reply, reply_cap, "{\"ok\":true,\"hdr\":\"%s\",\"bitDepth\":%d}", mode, proj->bit_depth);
        return 0;
    }
    if (strcmp(op, "add_png") == 0 && proj->clip_count < CF_MAX_CLIPS) {
        cf_clip_t *c = &proj->clips[proj->clip_count++];
        memset(c, 0, sizeof(*c));
        snprintf(c->id, sizeof(c->id), "clip_%d", proj->clip_count);
        snprintf(c->name, sizeof(c->name), "PNG %d", proj->clip_count);
        extract_json_str(json_cmd, "name", c->name, sizeof(c->name));
        extract_json_str(json_cmd, "path", c->png_path, sizeof(c->png_path));
        double start = 0.0, dur = 6.0, track = 0, x = 0.5, y = 0.5, sc = 1.0;
        extract_json_num(json_cmd, "start", &start);
        extract_json_num(json_cmd, "duration", &dur);
        extract_json_num(json_cmd, "track", &track);
        extract_json_num(json_cmd, "x", &x);
        extract_json_num(json_cmd, "y", &y);
        extract_json_num(json_cmd, "scale", &sc);
        c->start_time = start;
        c->duration = dur;
        c->track = (int)track;
        c->visible = true;
        c->x = (float)x;
        c->y = (float)y;
        c->scale = (float)sc;
        c->opacity = 1.0f;
        c->sprite_type = 2;
        init_default_vfx(&c->vfx);
        snprintf(reply, reply_cap, "{\"ok\":true,\"id\":\"%s\",\"clips\":%d}", c->id, proj->clip_count);
        return 0;
    }
    if (strcmp(op, "set_vfx") == 0 && proj->clip_count > 0) {
        cf_clip_t *c = &proj->clips[0];
        double v = 0;
        if (extract_json_num(json_cmd, "brightness", &v)) c->vfx.brightness = (float)v;
        if (extract_json_num(json_cmd, "contrast", &v)) c->vfx.contrast = (float)v;
        if (extract_json_num(json_cmd, "saturation", &v)) c->vfx.saturation = (float)v;
        if (extract_json_num(json_cmd, "glow", &v)) c->vfx.glow = (float)v;
        if (extract_json_num(json_cmd, "hdrGain", &v)) c->vfx.hdr_gain = (float)v;
        snprintf(reply, reply_cap, "{\"ok\":true,\"clip\":\"%s\"}", c->id);
        return 0;
    }
    if (strcmp(op, "set_gpu") == 0) {
        char backend[32] = "auto";
        extract_json_str(json_cmd, "backend", backend, sizeof(backend));
        if (strcmp(backend, "arc-vaapi") == 0 || strcmp(backend, "arc_a770_vaapi") == 0 || strcmp(backend, "intel-arc") == 0)
            proj->gpu_backend = CF_GPU_ARC_VAAPI;
        else if (strcmp(backend, "arc-qsv") == 0 || strcmp(backend, "arc_a770_qsv") == 0)
            proj->gpu_backend = CF_GPU_ARC_QSV;
        else if (strcmp(backend, "amd-vaapi") == 0 || strcmp(backend, "amd-radeon") == 0 || strcmp(backend, "radeon") == 0)
            proj->gpu_backend = CF_GPU_AMD_VAAPI;
        else if (strcmp(backend, "amd-amf") == 0 || strcmp(backend, "amf") == 0)
            proj->gpu_backend = CF_GPU_AMD_AMF;
        else if (strcmp(backend, "nvidia-nvenc") == 0 || strcmp(backend, "nvidia") == 0 || strcmp(backend, "nvenc") == 0)
            proj->gpu_backend = CF_GPU_NVIDIA_NVENC;
        else if (strcmp(backend, "android-snapdragon") == 0 || strcmp(backend, "snapdragon") == 0 || strcmp(backend, "qcom") == 0 || strcmp(backend, "qualcomm") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_SNAPDRAGON;
        else if (strcmp(backend, "android-mediatek") == 0 || strcmp(backend, "mediatek") == 0 || strcmp(backend, "mtk") == 0 || strcmp(backend, "dimensity") == 0 || strcmp(backend, "helio") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_MEDIATEK;
        else if (strcmp(backend, "android-unisoc") == 0 || strcmp(backend, "unisoc") == 0 || strcmp(backend, "sprd") == 0 || strcmp(backend, "spreadtrum") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_UNISOC;
        else if (strcmp(backend, "android-kirin") == 0 || strcmp(backend, "kirin") == 0 || strcmp(backend, "huawei") == 0 || strcmp(backend, "hisilicon") == 0 || strcmp(backend, "harmonyos") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_KIRIN;
        else if (strcmp(backend, "android-exynos") == 0 || strcmp(backend, "exynos") == 0 || strcmp(backend, "samsung") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_EXYNOS;
        else if (strcmp(backend, "android-tensor") == 0 || strcmp(backend, "tensor") == 0 || strcmp(backend, "pixel") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_TENSOR;
        else if (strcmp(backend, "android-rockchip") == 0 || strcmp(backend, "rockchip") == 0 || strcmp(backend, "allwinner") == 0 || strcmp(backend, "amlogic") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_ROCKCHIP;
        else if (strcmp(backend, "android-mediacodec") == 0 || strcmp(backend, "android") == 0 || strcmp(backend, "mediacodec") == 0)
            proj->gpu_backend = CF_GPU_ANDROID_MEDIACODEC;
        else if (strcmp(backend, "cpu") == 0)
            proj->gpu_backend = CF_GPU_CPU;
        else
            proj->gpu_backend = CF_GPU_AUTO;
        extract_json_str(json_cmd, "device", proj->dri_device, sizeof(proj->dri_device));
        snprintf(reply, reply_cap, "{\"ok\":true,\"gpu\":\"%s\",\"device\":\"%s\"}",
                 backend, proj->dri_device[0] ? proj->dri_device : "/dev/dri/renderD128");
        return 0;
    }
    if (strcmp(op, "trim_clip") == 0 && proj->clip_count > 0) {
        cf_clip_t *c = &proj->clips[0];
        double v = 0;
        if (extract_json_num(json_cmd, "start", &v)) c->start_time = v;
        if (extract_json_num(json_cmd, "duration", &v)) c->duration = v > 0.1 ? v : 0.1;
        if (extract_json_num(json_cmd, "inPoint", &v)) c->in_point = v >= 0 ? v : 0;
        if (extract_json_num(json_cmd, "outPoint", &v)) c->out_point = v >= 0 ? v : 0;
        snprintf(reply, reply_cap, "{\"ok\":true,\"clip\":\"%s\",\"start\":%.2f,\"duration\":%.2f}",
                 c->id, c->start_time, c->duration);
        return 0;
    }
    if (strcmp(op, "add_transition") == 0 && proj->clip_count > 0) {
        cf_clip_t *c = &proj->clips[0];
        char type[32] = "dissolve";
        char side[16] = "in";
        double dur = 0.6;
        extract_json_str(json_cmd, "type", type, sizeof(type));
        extract_json_str(json_cmd, "side", side, sizeof(side));
        extract_json_num(json_cmd, "duration", &dur);
        cf_transition_t tr = CF_TRANS_DISSOLVE;
        if (strcmp(type, "wipeL") == 0) tr = CF_TRANS_WIPE_L;
        else if (strcmp(type, "wipeR") == 0) tr = CF_TRANS_WIPE_R;
        else if (strcmp(type, "zoom") == 0) tr = CF_TRANS_ZOOM;
        else if (strcmp(type, "iris") == 0) tr = CF_TRANS_IRIS;
        else if (strcmp(type, "fadeBlk") == 0) tr = CF_TRANS_FADE_BLK;
        else if (strcmp(type, "flashHdr") == 0) tr = CF_TRANS_FLASH_HDR;
        if (strcmp(side, "out") == 0) { c->trans_out = tr; c->trans_out_dur = dur; }
        else { c->trans_in = tr; c->trans_in_dur = dur; }
        snprintf(reply, reply_cap, "{\"ok\":true,\"transition\":\"%s\",\"duration\":%.2f}", type, dur);
        return 0;
    }
    snprintf(reply, reply_cap, "{\"ok\":false,\"error\":\"Operacion desconocida: %s\"}", op);
    return -1;
}
