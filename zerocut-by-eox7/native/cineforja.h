#ifndef CINEFORJA_H
#define CINEFORJA_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define CF_MAX_CLIPS        64
#define CF_MAX_KEYFRAMES    64
#define CF_MAX_PATH_POINTS  64
#define CF_MAX_AUDIO_TRACKS 16
#define CF_MAX_VISEMES      4096
#define CF_MAX_NAME         128
#define CF_MAX_PATH         512
#define CF_VERSION          "1.0.0"

/* ---- Enums ---- */

typedef enum {
    CF_BG_COSMIC_NEBULA = 0,
    CF_BG_AURORA_WAVES  = 1,
    CF_BG_CINEMA_GRID   = 2,
    CF_BG_GOLD_PARTICLES= 3,
    CF_BG_LIVING_GRAD   = 4,
    CF_BG_GEO_TUNNEL    = 5,
    CF_BG_BOKEH_RAIN    = 6,
    CF_BG_STUDIO_DARK   = 7
} cf_bg_preset_t;

typedef enum {
    CF_EASE_LINEAR = 0,
    CF_EASE_IN     = 1,
    CF_EASE_OUT    = 2,
    CF_EASE_IN_OUT = 3,
    CF_EASE_BOUNCE = 4,
    CF_EASE_SPRING = 5
} cf_easing_t;

typedef enum {
    CF_TRANS_NONE      = 0,
    CF_TRANS_DISSOLVE  = 1,
    CF_TRANS_WIPE_L    = 2,
    CF_TRANS_WIPE_R    = 3,
    CF_TRANS_WIPE_U    = 4,
    CF_TRANS_WIPE_D    = 5,
    CF_TRANS_ZOOM      = 6,
    CF_TRANS_IRIS      = 7,
    CF_TRANS_SLIDE     = 8,
    CF_TRANS_FADE_BLK  = 9,
    CF_TRANS_FLASH_HDR = 10
} cf_transition_t;

typedef enum {
    CF_BLEND_NORMAL   = 0,
    CF_BLEND_SCREEN   = 1,
    CF_BLEND_MULTIPLY = 2,
    CF_BLEND_ADD      = 3,
    CF_BLEND_OVERLAY  = 4
} cf_blend_t;

typedef enum {
    CF_HDR_SDR = 0, /* Rec.709 8/10-bit */
    CF_HDR_PQ  = 1, /* HDR10 BT.2020 SMPTE ST 2084 */
    CF_HDR_HLG = 2  /* HLG BT.2020 ARIB STD-B67 */
} cf_hdr_mode_t;

typedef enum {
    CF_CODEC_HEVC10   = 0, /* libx265 / hevc_vaapi / hevc_qsv Main10 */
    CF_CODEC_PRORES10 = 1, /* prores_ks 422 HQ 10-bit */
    CF_CODEC_AV1_10   = 2, /* av1_vaapi / av1_qsv / libsvtav1 10-bit */
    CF_CODEC_H264     = 3  /* h264_vaapi / h264_qsv / libx264 */
} cf_codec_t;

typedef enum {
    CF_GPU_AUTO               = 0, /* Auto-detecta Linux GPU (Intel Arc/AMD/NVIDIA) o Android SoC (MediaCodec) -> CPU */
    CF_GPU_ARC_VAAPI          = 1, /* Intel Arc (A/B/Pro/Core Ultra) — VAAPI (iHD) */
    CF_GPU_ARC_QSV            = 2, /* Intel Arc (A/B/Pro/Core Ultra) — QSV / oneVPL */
    CF_GPU_AMD_VAAPI          = 3, /* AMD Radeon (RX 500..9000 / RDNA / APU) — VAAPI (Mesa radeonsi) */
    CF_GPU_AMD_AMF            = 4, /* AMD Radeon — AMF (hevc_amf / av1_amf / h264_amf) */
    CF_GPU_CPU                = 5, /* Software CPU (libx265 / libsvtav1 / libx264) */
    CF_GPU_NVIDIA_NVENC       = 6, /* NVIDIA GeForce / RTX / Quadro — NVENC (hevc_nvenc / av1_nvenc / h264_nvenc) */
    CF_GPU_ANDROID_SNAPDRAGON = 7, /* Android Qualcomm Snapdragon (Adreno / Venus / QCOM MediaCodec) */
    CF_GPU_ANDROID_MEDIATEK   = 8, /* Android MediaTek Dimensity / Helio (Mali / Immortalis / VCU MediaCodec) */
    CF_GPU_ANDROID_UNISOC     = 9, /* Android Unisoc Tiger / Spreadtrum (PowerVR / Mali / SPRD MediaCodec) */
    CF_GPU_ANDROID_KIRIN      = 10,/* Android / HarmonyOS Huawei HiSilicon Kirin (MediaCodec) */
    CF_GPU_ANDROID_EXYNOS     = 11,/* Android Samsung Exynos (Xclipse / Mali / MediaCodec) */
    CF_GPU_ANDROID_TENSOR     = 12,/* Android Google Tensor (Pixel / MediaCodec) */
    CF_GPU_ANDROID_ROCKCHIP   = 13,/* Android Rockchip / Allwinner / AMLogic (MediaCodec) */
    CF_GPU_ANDROID_MEDIACODEC = 14 /* Android generico (MediaCodec / Termux NDK) */
} cf_gpu_backend_t;

typedef enum {
    CF_VIS_REST = 0,
    CF_VIS_A    = 1,
    CF_VIS_E    = 2,
    CF_VIS_I    = 3,
    CF_VIS_O    = 4,
    CF_VIS_U    = 5,
    CF_VIS_MBP  = 6,
    CF_VIS_FV   = 7
} cf_viseme_t;

/* ---- Core Data Types ---- */

typedef struct {
    float r, g, b, a; /* Linear light float32 RGBA (HDR supports values > 1.0) */
} cf_pixel_f32_t;

typedef struct {
    int width;
    int height;
    cf_pixel_f32_t *pixels;
} cf_image_t;

typedef struct {
    float x; /* normalized 0..1 */
    float y; /* normalized 0..1 */
} cf_vec2_t;

typedef struct {
    double time;       /* seconds relative to clip start */
    float  x, y;       /* normalized 0..1 */
    float  scale;
    float  rotation;   /* degrees */
    float  opacity;    /* 0..1 */
    cf_easing_t easing;
} cf_keyframe_t;

typedef struct {
    float brightness;    /* -1..1 */
    float contrast;      /* 0..3 (1 = neutral) */
    float saturation;    /* 0..3 (1 = neutral) */
    float hue_deg;       /* -180..180 */
    float blur;          /* 0..20 px */
    float glow;          /* 0..2 */
    float vignette;      /* 0..1 */
    float grain;         /* 0..1 */
    float chroma_shift;  /* 0..12 px */
    float shake;         /* 0..1 */
    float glitch;        /* 0..1 */
    float hdr_gain;      /* 0.5..4.0 nits multiplier */
} cf_vfx_t;

typedef struct {
    char id[32];
    char name[CF_MAX_NAME];
    char png_path[CF_MAX_PATH]; /* empty => procedural built-in sprite */
    int  sprite_type;           /* 0=custom media, 1=avatar, 2=badge, 3=prism, 4=title */
    int  track;                 /* 0..7 */
    double start_time;
    double duration;
    double in_point;            /* trim in seconds for video/audio */
    double out_point;           /* trim out seconds (0 = full duration) */
    bool visible;
    bool locked;

    /* Base transform */
    float x, y;
    float scale;
    float rotation;
    float opacity;
    cf_blend_t blend;

    /* Motion path (Catmull-Rom / polyline through normalized points) */
    int path_count;
    cf_vec2_t path[CF_MAX_PATH_POINTS];
    bool path_enabled;
    bool path_auto_orient;
    bool path_loop;
    bool path_pingpong;
    float path_speed;
    cf_easing_t path_easing;

    /* Keyframes */
    int kf_count;
    cf_keyframe_t keyframes[CF_MAX_KEYFRAMES];

    /* Effects & transitions */
    cf_vfx_t vfx;
    cf_transition_t trans_in;
    double trans_in_dur;
    cf_transition_t trans_out;
    double trans_out_dur;

    /* Lip-sync target */
    bool lipsync_enabled;

    /* Cached decoded image (owned by engine) */
    cf_image_t *cached_img;
} cf_clip_t;

typedef struct {
    char id[32];
    char name[CF_MAX_NAME];
    char file_path[CF_MAX_PATH];
    double start_time;
    double duration;
    float volume;        /* 0..2 */
    float pan;           /* -1..1 */
    bool muted;
    bool solo;
    float fade_in;
    float fade_out;
    bool voice_enhance;  /* AI DSP voice clarity chain */
    float denoise_amt;   /* 0..1 */
    float presence_db;   /* 0..12 dB */
    float comp_ratio;    /* 1..10 */
    float target_lufs;   /* e.g. -14.0 */
} cf_audio_track_t;

typedef struct {
    double time;
    cf_viseme_t viseme;
    float energy;        /* 0..1 */
    float openness;      /* 0..1 */
} cf_viseme_frame_t;

typedef struct {
    char color_hex_a[16];
    char color_hex_b[16];
    cf_bg_preset_t preset;
    float speed;
    float intensity;
    float hdr_peak; /* linear light peak > 1.0 in HDR */
} cf_bg_config_t;

typedef struct {
    char title[CF_MAX_NAME];
    int width;
    int height;
    int fps;
    double duration;
    cf_hdr_mode_t hdr_mode;
    int bit_depth;      /* 8 or 10 */
    int max_cll;        /* nits, default 1000 */
    int max_fall;       /* nits, default 400 */
    cf_gpu_backend_t gpu_backend;
    char dri_device[CF_MAX_PATH]; /* default /dev/dri/renderD128 */

    cf_bg_config_t bg;

    int clip_count;
    cf_clip_t clips[CF_MAX_CLIPS];

    int audio_count;
    cf_audio_track_t audio_tracks[CF_MAX_AUDIO_TRACKS];

    int viseme_count;
    cf_viseme_frame_t visemes[CF_MAX_VISEMES];
} cf_project_t;

typedef struct {
    int width;
    int height;
    int fps;
    cf_codec_t codec;
    cf_hdr_mode_t hdr_mode;
    cf_gpu_backend_t gpu_backend;
    char dri_device[CF_MAX_PATH];
    int bit_depth;
    int crf;
    int sample_rate;
    int max_cll;
    int max_fall;
    char output_path[CF_MAX_PATH];
} cf_export_opts_t;

typedef struct {
    float rms_db;
    float peak_db;
    float lufs_est;
    int   sample_rate;
    int   channels;
    double duration;
    int   viseme_count;
} cf_audio_report_t;

/* ---- Engine API (engine.c) ---- */
void cf_project_init_default(cf_project_t *proj);
void cf_project_free(cf_project_t *proj);
void cf_project_set_format(cf_project_t *proj, const char *fmt_name, int is_4k);
cf_image_t *cf_image_create(int w, int h);
void cf_image_free(cf_image_t *img);
cf_image_t *cf_image_load_via_ffmpeg(const char *path);
int cf_image_write_ppm16(const cf_image_t *img, const char *path);

float cf_apply_easing(cf_easing_t easing, float t);
cf_vec2_t cf_eval_path(const cf_clip_t *clip, double local_t, float *out_angle_deg);
cf_viseme_t cf_sample_viseme(const cf_project_t *proj, double t, float *out_openness);
void cf_eval_clip_transform(const cf_clip_t *clip, double local_t,
                            float *x, float *y, float *scale, float *rot, float *opacity);
void cf_render_background(const cf_bg_config_t *bg, double t, cf_image_t *dst);
void cf_render_frame(cf_project_t *proj, double t, cf_image_t *dst);
int cf_project_save_json(const cf_project_t *proj, const char *path);
int cf_project_load_json(cf_project_t *proj, const char *path);
size_t cf_project_to_json(const cf_project_t *proj, char *buf, size_t cap);
int cf_project_apply_command(cf_project_t *proj, const char *json_cmd, char *reply, size_t reply_cap);
const char *cf_viseme_name(cf_viseme_t v);

/* ---- Audio DSP & Lip-Sync AI (audio_ai.c) ---- */
int cf_audio_enhance_wav(const char *in_path, const char *out_path,
                         float denoise_amt, float presence_db,
                         float comp_ratio, float target_lufs,
                         cf_audio_report_t *report);
int cf_audio_analyze_lipsync(const char *audio_path, int fps,
                             cf_viseme_frame_t *out_frames, int max_frames,
                             int *out_count, cf_audio_report_t *report);
int cf_audio_mix_tracks(const cf_project_t *proj, const char *out_wav, int sample_rate);
int cf_audio_generate_test_voice(const char *out_wav, double duration_sec, int sample_rate);

/* ---- 4K 10-Bit HDR Export (export_hdr.c) ---- */
int cf_export_video(cf_project_t *proj, const cf_export_opts_t *opts,
                    void (*progress_cb)(int frame, int total, void *ud), void *ud);
void cf_export_opts_default(const cf_project_t *proj, cf_export_opts_t *opts);
int cf_build_ffmpeg_stream_cmd(const cf_export_opts_t *opts, const char *img_codec,
                               const char *audio_wav_path, int smooth_slowmo,
                               char *out_cmd, size_t out_cap,
                               char *out_backend_name, size_t name_cap);

/* ---- Neural Engine & Hardware Gating (neural_engine.c — estilo Pinguino-azul) ---- */
#define CF_NE_MIN_VRAM_MB 4096U
#define CF_NE_MIN_RAM_MB  12288U

typedef enum {
    CF_NE_ULTRA_QUALITY = 0,
    CF_NE_QUALITY       = 1,
    CF_NE_BALANCED      = 2,
    CF_NE_PERFORMANCE   = 3,
    CF_NE_ULTRA_PERF    = 4
} cf_ne_preset_t;

typedef struct {
    int16_t dx;
    int16_t dy;
} cf_motion_vec_t;

typedef struct {
    char platform[16];  /* "pc" | "android" */
    char soc[160];
    char gpu[160];
    char tier[48];
    uint32_t vram_mb;
    uint32_t ram_mb;
    bool neural_allowed;
    char reason[256];
} cf_hw_info_t;

void cf_probe_hardware(cf_hw_info_t *out);
void cf_hw_to_json(const cf_hw_info_t *hw, char *buf, size_t cap);
float cf_ne_preset_scale(cf_ne_preset_t preset);
void cf_ne_estimate_motion_vectors(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                   int width, int height, cf_motion_vec_t *out_mvs,
                                   int block_size, int search_radius);
void cf_ne_upscale_rgba(const uint8_t *in_rgba, int in_w, int in_h,
                        uint8_t *out_rgba, int out_w, int out_h, float sharpness);
void cf_ne_interpolate_frame(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                             const cf_motion_vec_t *mvs, int width, int height,
                             int block_size, float alpha, uint8_t *out_rgba);
void cf_ne_denoise_rgba(const uint8_t *in_rgba, int width, int height,
                        float strength, uint8_t *out_rgba);

/* ---- Embedded Zero-Dependency HTTP Server (http_server.c) ---- */
int cf_http_serve(cf_project_t *proj, const char *html_path, int port);

#endif /* CINEFORJA_H */
