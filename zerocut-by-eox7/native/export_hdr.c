#include "cineforja.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static float clampf_e(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* SMPTE ST 2084 (PQ) Inverse EOTF: linear light (1.0 = 100 nits) -> PQ code [0..1] */
static float linear_to_pq(float nits_norm) {
    float L = clampf_e(nits_norm * 100.0f / 10000.0f, 0.0f, 1.0f);
    const float m1 = 2610.0f / 16384.0f;
    const float m2 = 2523.0f / 4096.0f * 128.0f;
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = 2413.0f / 4096.0f * 32.0f;
    const float c3 = 2392.0f / 4096.0f * 32.0f;
    float Lp = powf(L, m1);
    return powf((c1 + c2 * Lp) / (1.0f + c3 * Lp), m2);
}

/* HLG (ARIB STD-B67) OETF */
static float linear_to_hlg(float L) {
    L = clampf_e(L * 0.25f, 0.0f, 1.0f);
    const float a = 0.17883277f;
    const float b = 0.28466892f;
    const float c = 0.55991073f;
    if (L <= 1.0f / 12.0f) return sqrtf(3.0f * L);
    return a * logf(12.0f * L - b) + c;
}

/* Rec.709 / sRGB linear -> encoded */
static float linear_to_srgb(float L) {
    L = clampf_e(L, 0.0f, 1.0f);
    if (L <= 0.0031308f) return L * 12.92f;
    return 1.055f * powf(L, 1.0f / 2.4f) - 0.055f;
}

static bool ffmpeg_has_encoder(const char *enc) {
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "ffmpeg -hide_banner -encoders 2>/dev/null | grep -qw '%s'", enc);
    return system(cmd) == 0;
}

static bool is_safe_dev_path(const char *p) {
    if (!p || !p[0]) return false;
    for (size_t i = 0; p[i]; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == '\'' || c == '`' || c == '$' ||
            c == ';' || c == '|' || c == '&' || c == '>' || c == '<') {
            return false;
        }
    }
    return true;
}

/* Reads PCI vendor ID from sysfs for a DRI render node: 0x8086 = Intel, 0x1002 = AMD, 0x10de = NVIDIA, 0 = unknown */
static unsigned int detect_dri_vendor(const char *dev_path) {
    if (!dev_path) return 0;
    const char *base = strrchr(dev_path, '/');
    base = base ? base + 1 : dev_path;
    char sysfs[256];
    snprintf(sysfs, sizeof(sysfs), "/sys/class/drm/%s/device/vendor", base);
    FILE *fp = fopen(sysfs, "r");
    if (!fp) return 0;
    unsigned int vendor = 0;
    if (fscanf(fp, "%x", &vendor) != 1) vendor = 0;
    fclose(fp);
    return vendor;
}

static bool find_dri_device(unsigned int prefer_vendor, char *out_dev, size_t out_sz) {
    char first_any[64] = "";
    for (int i = 128; i <= 135; i++) {
        char cand[64];
        snprintf(cand, sizeof(cand), "/dev/dri/renderD%d", i);
        if (access(cand, R_OK | W_OK) != 0) continue;
        unsigned int v = detect_dri_vendor(cand);
        if (prefer_vendor != 0 && v == prefer_vendor) {
            snprintf(out_dev, out_sz, "%s", cand);
            return true;
        }
        if (!first_any[0] && (v == 0x8086 || v == 0x1002 || v == 0x10de || v == 0)) {
            snprintf(first_any, sizeof(first_any), "%s", cand);
        }
    }
    if (first_any[0]) {
        snprintf(out_dev, out_sz, "%s", first_any);
        return true;
    }
    return false;
}

static bool is_android_backend(cf_gpu_backend_t b) {
    return b >= CF_GPU_ANDROID_SNAPDRAGON && b <= CF_GPU_ANDROID_MEDIACODEC;
}

static bool is_android_env(void) {
#if defined(__ANDROID__)
    return true;
#else
    return access("/system/build.prop", F_OK) == 0 ||
           access("/system/bin/getprop", F_OK) == 0 ||
           access("/data/data/com.termux/files/usr/bin/ffmpeg", F_OK) == 0;
#endif
}

static void read_getprop(const char *prop, char *out, size_t out_sz) {
    out[0] = '\0';
    if (!is_android_env()) return;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "getprop %s 2>/dev/null", prop);
    FILE *fp = popen(cmd, "r");
    if (!fp) return;
    if (fgets(out, (int)out_sz, fp)) {
        size_t l = strlen(out);
        while (l > 0 && (out[l - 1] == '\n' || out[l - 1] == '\r' || out[l - 1] == ' ')) out[--l] = '\0';
    }
    pclose(fp);
}

static bool str_contains_ic(const char *hay, const char *needle) {
    if (!hay || !needle || !needle[0]) return false;
    size_t nl = strlen(needle);
    for (size_t i = 0; hay[i]; i++) {
        size_t j = 0;
        while (j < nl && hay[i + j]) {
            unsigned char a = (unsigned char)hay[i + j];
            unsigned char b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (unsigned char)(b + 32);
            if (a != b) break;
            j++;
        }
        if (j == nl) return true;
    }
    return false;
}

static cf_gpu_backend_t detect_android_soc(void) {
    char p1[128], p2[128], p3[128], p4[128], combined[560];
    read_getprop("ro.soc.manufacturer", p1, sizeof(p1));
    read_getprop("ro.hardware", p2, sizeof(p2));
    read_getprop("ro.board.platform", p3, sizeof(p3));
    read_getprop("ro.hardware.chipname", p4, sizeof(p4));
    snprintf(combined, sizeof(combined), "%s %s %s %s", p1, p2, p3, p4);

    if (str_contains_ic(combined, "qcom") || str_contains_ic(combined, "qualcomm") ||
        str_contains_ic(combined, "snapdragon") || str_contains_ic(combined, "msm") ||
        str_contains_ic(combined, "sdm") || str_contains_ic(combined, "sm8") ||
        str_contains_ic(combined, "sm7") || str_contains_ic(combined, "sm6") ||
        str_contains_ic(combined, "kona") || str_contains_ic(combined, "lahaina") ||
        str_contains_ic(combined, "taro") || str_contains_ic(combined, "kalama") ||
        str_contains_ic(combined, "pineapple") || str_contains_ic(combined, "adreno")) {
        return CF_GPU_ANDROID_SNAPDRAGON;
    }
    if (str_contains_ic(combined, "mediatek") || str_contains_ic(combined, "dimensity") ||
        str_contains_ic(combined, "helio") || str_contains_ic(combined, "mt6") ||
        str_contains_ic(combined, "mt8") || str_contains_ic(combined, "mtk")) {
        return CF_GPU_ANDROID_MEDIATEK;
    }
    if (str_contains_ic(combined, "unisoc") || str_contains_ic(combined, "spreadtrum") ||
        str_contains_ic(combined, "sprd") || str_contains_ic(combined, "ums") ||
        str_contains_ic(combined, "sc98") || str_contains_ic(combined, "t606") ||
        str_contains_ic(combined, "t612") || str_contains_ic(combined, "t616") ||
        str_contains_ic(combined, "t618") || str_contains_ic(combined, "t700") ||
        str_contains_ic(combined, "t760") || str_contains_ic(combined, "t820")) {
        return CF_GPU_ANDROID_UNISOC;
    }
    if (str_contains_ic(combined, "kirin") || str_contains_ic(combined, "hisilicon") ||
        str_contains_ic(combined, "hisi") || str_contains_ic(combined, "hi36") ||
        str_contains_ic(combined, "hi62") || str_contains_ic(combined, "huawei") ||
        str_contains_ic(combined, "harmony")) {
        return CF_GPU_ANDROID_KIRIN;
    }
    if (str_contains_ic(combined, "exynos") || str_contains_ic(combined, "samsung") ||
        str_contains_ic(combined, "s5e") || str_contains_ic(combined, "universal")) {
        return CF_GPU_ANDROID_EXYNOS;
    }
    if (str_contains_ic(combined, "tensor") || str_contains_ic(combined, "gs101") ||
        str_contains_ic(combined, "gs201") || str_contains_ic(combined, "zuma")) {
        return CF_GPU_ANDROID_TENSOR;
    }
    if (str_contains_ic(combined, "rockchip") || str_contains_ic(combined, "rk3") ||
        str_contains_ic(combined, "allwinner") || str_contains_ic(combined, "sunxi") ||
        str_contains_ic(combined, "amlogic") || str_contains_ic(combined, "meson")) {
        return CF_GPU_ANDROID_ROCKCHIP;
    }
    return CF_GPU_ANDROID_MEDIACODEC;
}

static const char *gpu_backend_label(cf_gpu_backend_t b) {
    switch (b) {
        case CF_GPU_ARC_VAAPI:          return "arc-vaapi";
        case CF_GPU_ARC_QSV:            return "arc-qsv";
        case CF_GPU_AMD_VAAPI:          return "amd-vaapi";
        case CF_GPU_AMD_AMF:            return "amd-amf";
        case CF_GPU_NVIDIA_NVENC:       return "nvidia-nvenc";
        case CF_GPU_ANDROID_SNAPDRAGON: return "android-snapdragon";
        case CF_GPU_ANDROID_MEDIATEK:   return "android-mediatek";
        case CF_GPU_ANDROID_UNISOC:     return "android-unisoc";
        case CF_GPU_ANDROID_KIRIN:      return "android-kirin";
        case CF_GPU_ANDROID_EXYNOS:     return "android-exynos";
        case CF_GPU_ANDROID_TENSOR:     return "android-tensor";
        case CF_GPU_ANDROID_ROCKCHIP:   return "android-rockchip";
        case CF_GPU_ANDROID_MEDIACODEC: return "android-mediacodec";
        case CF_GPU_CPU:                return "cpu";
        default:                        return "auto";
    }
}

static void build_android_mediacodec_enc(cf_gpu_backend_t backend, cf_codec_t codec, cf_hdr_mode_t hdr,
                                         int w, int h, int crf, const char *smooth_vf,
                                         char *enc_buf, size_t enc_sz) {
    /* Bitrate adaptativo por resolucion y familia SoC (MediaCodec trabaja mejor con -b:v) */
    int is_4k = (w >= 3000 || h >= 2000);
    int is_1080 = (w >= 1600 || h >= 1000);
    int base_mbps = is_4k ? 28 : (is_1080 ? 12 : 6);
    if (crf <= 16) base_mbps = (base_mbps * 4) / 3;
    else if (crf >= 22) base_mbps = (base_mbps * 3) / 4;
    if (backend == CF_GPU_ANDROID_UNISOC || backend == CF_GPU_ANDROID_ROCKCHIP) {
        /* Perfil mas conservador y compatible para decoders/encoders Unisoc y Rockchip */
        if (base_mbps > 20) base_mbps = 20;
    } else if (backend == CF_GPU_ANDROID_SNAPDRAGON || backend == CF_GPU_ANDROID_TENSOR) {
        if (is_4k) base_mbps = 35;
    }
    char vf_part[160] = "";
    if (smooth_vf) {
        snprintf(vf_part, sizeof(vf_part), "-vf '%sscale=%d:%d' ", smooth_vf, w, h);
    }
    if (codec == CF_CODEC_AV1_10) {
        snprintf(enc_buf, enc_sz,
                 "%s-c:v av1_mediacodec -ndk_codec 1 -b:v %dM -pix_fmt nv12",
                 vf_part, base_mbps);
    } else if (codec == CF_CODEC_H264) {
        snprintf(enc_buf, enc_sz,
                 "%s-c:v h264_mediacodec -ndk_codec 1 -b:v %dM -pix_fmt nv12",
                 vf_part, base_mbps);
    } else {
        /* HEVC Main10 / Main via MediaCodec (HDR10 cuando el SoC lo soporta) */
        const char *pix = (hdr != CF_HDR_SDR &&
                           (backend == CF_GPU_ANDROID_SNAPDRAGON || backend == CF_GPU_ANDROID_MEDIATEK ||
                            backend == CF_GPU_ANDROID_EXYNOS || backend == CF_GPU_ANDROID_TENSOR))
                          ? "p010le" : "nv12";
        snprintf(enc_buf, enc_sz,
                 "%s-c:v hevc_mediacodec -ndk_codec 1 -b:v %dM -pix_fmt %s -tag:v hvc1",
                 vf_part, base_mbps, pix);
    }
}

static cf_gpu_backend_t resolve_gpu_backend(cf_gpu_backend_t requested, cf_codec_t codec,
                                            const char *req_dev, char *out_dev, size_t out_dev_sz) {
    if (requested == CF_GPU_CPU) {
        out_dev[0] = '\0';
        return CF_GPU_CPU;
    }

    const char *vaapi_enc = (codec == CF_CODEC_AV1_10) ? "av1_vaapi"
                          : (codec == CF_CODEC_H264)   ? "h264_vaapi" : "hevc_vaapi";
    const char *qsv_enc   = (codec == CF_CODEC_AV1_10) ? "av1_qsv"
                          : (codec == CF_CODEC_H264)   ? "h264_qsv" : "hevc_qsv";
    const char *amf_enc   = (codec == CF_CODEC_AV1_10) ? "av1_amf"
                          : (codec == CF_CODEC_H264)   ? "h264_amf" : "hevc_amf";
    const char *nvenc_enc = (codec == CF_CODEC_AV1_10) ? "av1_nvenc"
                          : (codec == CF_CODEC_H264)   ? "h264_nvenc" : "hevc_nvenc";
    const char *mc_enc    = (codec == CF_CODEC_AV1_10) ? "av1_mediacodec"
                          : (codec == CF_CODEC_H264)   ? "h264_mediacodec" : "hevc_mediacodec";

    bool has_vaapi = ffmpeg_has_encoder(vaapi_enc);
    bool has_qsv   = ffmpeg_has_encoder(qsv_enc);
    bool has_amf   = ffmpeg_has_encoder(amf_enc);
    bool has_nvenc = ffmpeg_has_encoder(nvenc_enc);
    bool has_mc    = ffmpeg_has_encoder(mc_enc);

    char chosen[CF_MAX_PATH] = "";
    if (req_dev && req_dev[0] && is_safe_dev_path(req_dev) && access(req_dev, R_OK | W_OK) == 0) {
        snprintf(chosen, sizeof(chosen), "%s", req_dev);
    }

    if (is_android_backend(requested)) {
        if (has_mc) {
            snprintf(out_dev, out_dev_sz, "mediacodec");
            return requested;
        }
        return CF_GPU_CPU;
    }

    if (requested == CF_GPU_NVIDIA_NVENC) {
        if (has_nvenc) {
            snprintf(out_dev, out_dev_sz, "%s", chosen[0] ? chosen : "cuda:0");
            return CF_GPU_NVIDIA_NVENC;
        }
        return CF_GPU_CPU;
    }

    if (requested == CF_GPU_AMD_AMF) {
        if (has_amf) {
            snprintf(out_dev, out_dev_sz, "%s", chosen[0] ? chosen : "/dev/dri/renderD128");
            return CF_GPU_AMD_AMF;
        }
        if (find_dri_device(0x1002, chosen, sizeof(chosen)) && has_vaapi) {
            snprintf(out_dev, out_dev_sz, "%s", chosen);
            return CF_GPU_AMD_VAAPI;
        }
        return CF_GPU_CPU;
    }

    if (requested == CF_GPU_AMD_VAAPI) {
        if (!chosen[0] || detect_dri_vendor(chosen) != 0x1002) {
            char amd_dev[64] = "";
            if (find_dri_device(0x1002, amd_dev, sizeof(amd_dev))) {
                snprintf(chosen, sizeof(chosen), "%s", amd_dev);
            }
        }
        if (chosen[0] && access(chosen, R_OK | W_OK) == 0 && has_vaapi) {
            snprintf(out_dev, out_dev_sz, "%s", chosen);
            return CF_GPU_AMD_VAAPI;
        }
        return has_amf ? CF_GPU_AMD_AMF : CF_GPU_CPU;
    }

    if (requested == CF_GPU_ARC_VAAPI || requested == CF_GPU_ARC_QSV) {
        if (!chosen[0] || detect_dri_vendor(chosen) != 0x8086) {
            char intel_dev[64] = "";
            if (find_dri_device(0x8086, intel_dev, sizeof(intel_dev))) {
                snprintf(chosen, sizeof(chosen), "%s", intel_dev);
            }
        }
        if (chosen[0] && access(chosen, R_OK | W_OK) == 0) {
            snprintf(out_dev, out_dev_sz, "%s", chosen);
            if (requested == CF_GPU_ARC_QSV && has_qsv) return CF_GPU_ARC_QSV;
            if (requested == CF_GPU_ARC_VAAPI && has_vaapi) return CF_GPU_ARC_VAAPI;
            if (has_vaapi) return CF_GPU_ARC_VAAPI;
            if (has_qsv) return CF_GPU_ARC_QSV;
        }
        return CF_GPU_CPU;
    }

    /* CF_GPU_AUTO: detecta Android MediaCodec o nodos DRI Linux (Intel 0x8086, AMD 0x1002, NVIDIA 0x10de) */
    if (is_android_env() && has_mc) {
        snprintf(out_dev, out_dev_sz, "mediacodec");
        return detect_android_soc();
    }
    if (!chosen[0] && !find_dri_device(0, chosen, sizeof(chosen))) {
        if (has_nvenc) { snprintf(out_dev, out_dev_sz, "cuda:0"); return CF_GPU_NVIDIA_NVENC; }
        if (has_mc)    { snprintf(out_dev, out_dev_sz, "mediacodec"); return detect_android_soc(); }
        return has_amf ? CF_GPU_AMD_AMF : CF_GPU_CPU;
    }
    unsigned int vendor = detect_dri_vendor(chosen);
    snprintf(out_dev, out_dev_sz, "%s", chosen);
    if (vendor == 0x10de) {
        if (has_nvenc) return CF_GPU_NVIDIA_NVENC;
    } else if (vendor == 0x1002) {
        if (has_vaapi) return CF_GPU_AMD_VAAPI;
        if (has_amf)   return CF_GPU_AMD_AMF;
    } else if (vendor == 0x8086) {
        if (has_vaapi) return CF_GPU_ARC_VAAPI;
        if (has_qsv)   return CF_GPU_ARC_QSV;
    } else {
        if (has_nvenc) return CF_GPU_NVIDIA_NVENC;
        if (has_vaapi) return CF_GPU_ARC_VAAPI;
        if (has_qsv)   return CF_GPU_ARC_QSV;
        if (has_amf)   return CF_GPU_AMD_AMF;
        if (has_mc)    return detect_android_soc();
    }
    return CF_GPU_CPU;
}

void cf_export_opts_default(const cf_project_t *proj, cf_export_opts_t *opts) {
    memset(opts, 0, sizeof(*opts));
    opts->width = proj->width;
    opts->height = proj->height;
    opts->fps = proj->fps;
    opts->codec = CF_CODEC_HEVC10;
    opts->hdr_mode = proj->hdr_mode;
    opts->gpu_backend = proj->gpu_backend;
    snprintf(opts->dri_device, sizeof(opts->dri_device), "%s",
             proj->dri_device[0] ? proj->dri_device : "/dev/dri/renderD128");
    opts->bit_depth = proj->hdr_mode == CF_HDR_SDR ? 8 : 10;
    opts->crf = 18;
    opts->sample_rate = 48000;
    opts->max_cll = proj->max_cll > 0 ? proj->max_cll : 1000;
    opts->max_fall = proj->max_fall > 0 ? proj->max_fall : 400;
    snprintf(opts->output_path, sizeof(opts->output_path), "cineforja_4k_hdr.mp4");
}

int cf_export_video(cf_project_t *proj, const cf_export_opts_t *opts,
                    void (*progress_cb)(int frame, int total, void *ud), void *ud) {
    if (!proj || !opts) return -1;
    int w = opts->width > 0 ? opts->width : proj->width;
    int h = opts->height > 0 ? opts->height : proj->height;
    int fps = opts->fps > 0 ? opts->fps : proj->fps;
    int total_frames = (int)(proj->duration * fps);
    if (total_frames < 1) total_frames = 1;

    char dev[CF_MAX_PATH] = "";
    const char *req_dev = opts->dri_device[0] ? opts->dri_device : "/dev/dri/renderD128";
    cf_gpu_backend_t backend = resolve_gpu_backend(opts->gpu_backend, opts->codec, req_dev, dev, sizeof(dev));

    if (backend == CF_GPU_ARC_VAAPI) {
        printf("[GPU] Usando aceleracion Intel Arc VAAPI (iHD) en %s\n", dev);
    } else if (backend == CF_GPU_ARC_QSV) {
        printf("[GPU] Usando aceleracion Intel Arc QSV/oneVPL en %s\n", dev);
    } else if (backend == CF_GPU_AMD_VAAPI) {
        printf("[GPU] Usando aceleracion AMD Radeon VAAPI (Mesa radeonsi) en %s\n", dev);
    } else if (backend == CF_GPU_AMD_AMF) {
        printf("[GPU] Usando aceleracion AMD Radeon AMF\n");
    } else if (backend == CF_GPU_NVIDIA_NVENC) {
        printf("[GPU] Usando aceleracion NVIDIA NVENC\n");
    } else if (is_android_backend(backend)) {
        printf("[GPU] Usando aceleracion Android MediaCodec (%s)\n", gpu_backend_label(backend));
    } else {
        printf("[CPU] Renderizador software (sin GPU compatible o sin encoder VAAPI/QSV/AMF/NVENC/MediaCodec)\n");
    }

    const char *tmp_wav = "/tmp/cineforja_mix.wav";
    bool has_audio = (proj->audio_count > 0 && cf_audio_mix_tracks(proj, tmp_wav, opts->sample_rate) == 0);

    const char *color_flags = "";
    if (opts->hdr_mode == CF_HDR_PQ) {
        color_flags = "-color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc";
    } else if (opts->hdr_mode == CF_HDR_HLG) {
        color_flags = "-color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc";
    } else {
        color_flags = "-color_primaries bt709 -color_trc bt709 -colorspace bt709";
    }

    const char *env_prefix = "";
    char hw_init[600] = "";
    char enc_buf[768] = "";

    if ((backend == CF_GPU_ARC_VAAPI || backend == CF_GPU_AMD_VAAPI) && opts->codec != CF_CODEC_PRORES10) {
        /* Intel Arc (A/B/Pro/Ultra) via iHD or AMD Radeon (RX 500..9000 / RDNA / APU) via Mesa radeonsi */
        env_prefix = (backend == CF_GPU_AMD_VAAPI) ? "LIBVA_DRIVER_NAME=radeonsi " : "LIBVA_DRIVER_NAME=iHD ";
        snprintf(hw_init, sizeof(hw_init), "-vaapi_device '%s'", dev);
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=%s,hwupload' -c:v av1_vaapi -profile:v main -qp %d -rc_mode CQP",
                     opts->hdr_mode == CF_HDR_SDR ? "nv12" : "p010le", opts->crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=nv12,hwupload' -c:v h264_vaapi -qp %d -rc_mode CQP", opts->crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=%s,hwupload' -c:v hevc_vaapi -profile:v %s -qp %d -rc_mode CQP -tag:v hvc1",
                     opts->hdr_mode == CF_HDR_SDR ? "nv12" : "p010le",
                     opts->hdr_mode == CF_HDR_SDR ? "main" : "main10", opts->crf);
        }
    } else if (backend == CF_GPU_AMD_AMF && opts->codec != CF_CODEC_PRORES10) {
        /* AMD Radeon AMF pipeline (cuando el sistema dispone de driver AMF / FFmpeg con *_amf) */
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v av1_amf -quality quality -rc cqp -qp_i %d -qp_p %d", opts->crf + 4, opts->crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v h264_amf -quality quality -rc cqp -qp_i %d -qp_p %d", opts->crf, opts->crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v hevc_amf -quality quality -profile:v %s -rc cqp -qp_i %d -qp_p %d -tag:v hvc1",
                     opts->hdr_mode == CF_HDR_SDR ? "main" : "main10", opts->crf, opts->crf);
        }
    } else if (backend == CF_GPU_ARC_QSV && opts->codec != CF_CODEC_PRORES10) {
        /* Intel Arc (A/B/Pro/Core Ultra) oneVPL / Quick Sync Video pipeline */
        snprintf(hw_init, sizeof(hw_init),
                 "-init_hw_device qsv=hw:%s -filter_hw_device hw", dev);
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=%s,hwupload=extra_hw_frames=64' -c:v av1_qsv -profile:v main -global_quality %d -low_power 0",
                     opts->hdr_mode == CF_HDR_SDR ? "nv12" : "p010le", opts->crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=nv12,hwupload=extra_hw_frames=64' -c:v h264_qsv -global_quality %d -low_power 0",
                     opts->crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf 'format=%s,hwupload=extra_hw_frames=64' -c:v hevc_qsv -profile:v %s -global_quality %d -low_power 0 -tag:v hvc1",
                     opts->hdr_mode == CF_HDR_SDR ? "nv12" : "p010le",
                     opts->hdr_mode == CF_HDR_SDR ? "main" : "main10", opts->crf);
        }
    } else if (backend == CF_GPU_NVIDIA_NVENC && opts->codec != CF_CODEC_PRORES10) {
        /* NVIDIA GeForce / RTX / Quadro NVENC pipeline */
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v av1_nvenc -preset p5 -rc vbr -cq %d -pix_fmt %s",
                     opts->crf + 4, opts->hdr_mode == CF_HDR_SDR ? "yuv420p" : "p010le");
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v h264_nvenc -preset p5 -rc vbr -cq %d -pix_fmt yuv420p", opts->crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v hevc_nvenc -preset p5 -rc vbr -cq %d -profile:v %s -pix_fmt %s -tag:v hvc1",
                     opts->crf,
                     opts->hdr_mode == CF_HDR_SDR ? "main" : "main10",
                     opts->hdr_mode == CF_HDR_SDR ? "yuv420p" : "p010le");
        }
    } else if (is_android_backend(backend) && opts->codec != CF_CODEC_PRORES10) {
        /* Android MediaCodec: Qualcomm Snapdragon, MediaTek, Unisoc, Huawei Kirin, Samsung Exynos, Tensor, Rockchip */
        build_android_mediacodec_enc(backend, opts->codec, opts->hdr_mode, w, h, opts->crf, NULL, enc_buf, sizeof(enc_buf));
    } else {
        /* CPU fallback */
        if (opts->codec == CF_CODEC_PRORES10) {
            snprintf(enc_buf, sizeof(enc_buf), "-c:v prores_ks -profile:v 3 -pix_fmt yuv422p10le");
        } else if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf), "-c:v libsvtav1 -pix_fmt yuv420p10le -crf %d", opts->crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf), "-c:v libx264 -pix_fmt yuv420p -crf %d -preset medium", opts->crf);
        } else if (opts->hdr_mode == CF_HDR_PQ) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v libx265 -pix_fmt yuv420p10le -crf %d -preset medium -tag:v hvc1 "
                     "-x265-params \"hdr-opt=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:"
                     "master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):"
                     "max-cll=%d,%d\"", opts->crf, opts->max_cll, opts->max_fall);
        } else if (opts->hdr_mode == CF_HDR_HLG) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-c:v libx265 -pix_fmt yuv420p10le -crf %d -preset medium -tag:v hvc1 "
                     "-x265-params \"colorprim=bt2020:transfer=arib-std-b67:colormatrix=bt2020nc\"", opts->crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf), "-c:v libx264 -pix_fmt yuv420p -crf %d -preset medium", opts->crf);
        }
    }

    char cmd[2200];
    if (has_audio) {
        snprintf(cmd, sizeof(cmd),
                 "%sffmpeg -y %s -f rawvideo -pix_fmt rgb48le -s %dx%d -r %d -i - -i '%s' "
                 "%s %s -c:a aac -b:a 192k -ar %d -shortest '%s'",
                 env_prefix, hw_init, w, h, fps, tmp_wav, color_flags, enc_buf, opts->sample_rate, opts->output_path);
    } else {
        snprintf(cmd, sizeof(cmd),
                 "%sffmpeg -y %s -f rawvideo -pix_fmt rgb48le -s %dx%d -r %d -i - "
                 "%s %s '%s'",
                 env_prefix, hw_init, w, h, fps, color_flags, enc_buf, opts->output_path);
    }

    FILE *pipe = popen(cmd, "w");
    if (!pipe) return -1;

    cf_image_t *frame_buf = cf_image_create(w, h);
    uint16_t *rgb16 = malloc((size_t)w * (size_t)h * 3 * sizeof(uint16_t));
    if (!frame_buf || !rgb16) {
        cf_image_free(frame_buf);
        free(rgb16);
        pclose(pipe);
        return -1;
    }

    for (int f = 0; f < total_frames; f++) {
        double t = (double)f / (double)fps;
        cf_render_frame(proj, t, frame_buf);

        size_t n = (size_t)w * (size_t)h;
        for (size_t i = 0; i < n; i++) {
            const cf_pixel_f32_t *p = &frame_buf->pixels[i];
            float r, g, b;
            if (opts->hdr_mode == CF_HDR_PQ) {
                r = linear_to_pq(p->r);
                g = linear_to_pq(p->g);
                b = linear_to_pq(p->b);
            } else if (opts->hdr_mode == CF_HDR_HLG) {
                r = linear_to_hlg(p->r);
                g = linear_to_hlg(p->g);
                b = linear_to_hlg(p->b);
            } else {
                r = linear_to_srgb(p->r);
                g = linear_to_srgb(p->g);
                b = linear_to_srgb(p->b);
            }
            rgb16[i * 3 + 0] = (uint16_t)(clampf_e(r, 0.0f, 1.0f) * 65535.0f + 0.5f);
            rgb16[i * 3 + 1] = (uint16_t)(clampf_e(g, 0.0f, 1.0f) * 65535.0f + 0.5f);
            rgb16[i * 3 + 2] = (uint16_t)(clampf_e(b, 0.0f, 1.0f) * 65535.0f + 0.5f);
        }

        if (fwrite(rgb16, sizeof(uint16_t), n * 3, pipe) != n * 3) {
            break;
        }
        if (progress_cb) progress_cb(f + 1, total_frames, ud);
    }

    free(rgb16);
    cf_image_free(frame_buf);
    int status = pclose(pipe);
    return status == 0 ? 0 : -1;
}

int cf_build_ffmpeg_stream_cmd(const cf_export_opts_t *opts, const char *img_codec,
                               const char *audio_wav_path, int smooth_slowmo,
                               char *out_cmd, size_t out_cap,
                               char *out_backend_name, size_t name_cap) {
    if (!opts || !out_cmd || out_cap == 0) return -1;
    int w = opts->width > 0 ? (opts->width / 2) * 2 : 1920;
    int h = opts->height > 0 ? (opts->height / 2) * 2 : 1080;
    int fps = opts->fps > 0 ? opts->fps : 30;
    const char *codec_in = (img_codec && strcmp(img_codec, "mjpeg") == 0) ? "mjpeg" : "png";

    char dev[CF_MAX_PATH] = "";
    const char *req_dev = opts->dri_device[0] ? opts->dri_device : "/dev/dri/renderD128";
    cf_gpu_backend_t backend = resolve_gpu_backend(opts->gpu_backend, opts->codec, req_dev, dev, sizeof(dev));

    const char *bname = gpu_backend_label(backend);
    if (out_backend_name && name_cap > 0) snprintf(out_backend_name, name_cap, "%s", bname);

    const char *color_flags = (opts->hdr_mode == CF_HDR_PQ)
        ? "-color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc"
        : (opts->hdr_mode == CF_HDR_HLG)
        ? "-color_primaries bt2020 -color_trc arib-std-b67 -colorspace bt2020nc"
        : "-color_primaries bt709 -color_trc bt709 -colorspace bt709";

    const char *smooth_vf = "";
    if (smooth_slowmo == 2) smooth_vf = "minterpolate=mi_mode=blend,";
    else if (smooth_slowmo == 1) smooth_vf = "tblend=all_mode=average,";

    const char *env_prefix = "";
    char hw_init[600] = "";
    char enc_buf[1024] = "";
    int crf = opts->crf > 0 ? opts->crf : 18;
    bool is_sdr = (opts->hdr_mode == CF_HDR_SDR);

    if ((backend == CF_GPU_ARC_VAAPI || backend == CF_GPU_AMD_VAAPI) && opts->codec != CF_CODEC_PRORES10) {
        env_prefix = (backend == CF_GPU_AMD_VAAPI) ? "LIBVA_DRIVER_NAME=radeonsi " : "LIBVA_DRIVER_NAME=iHD ";
        snprintf(hw_init, sizeof(hw_init), "-vaapi_device '%s'", dev);
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=%s,hwupload' -c:v av1_vaapi -profile:v main -qp %d -rc_mode CQP",
                     smooth_vf, w, h, is_sdr ? "nv12" : "p010le", crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=nv12,hwupload' -c:v h264_vaapi -qp %d -rc_mode CQP",
                     smooth_vf, w, h, crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=%s,hwupload' -c:v hevc_vaapi -profile:v %s -qp %d -rc_mode CQP -tag:v hvc1",
                     smooth_vf, w, h, is_sdr ? "nv12" : "p010le", is_sdr ? "main" : "main10", crf);
        }
    } else if (backend == CF_GPU_AMD_AMF && opts->codec != CF_CODEC_PRORES10) {
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v av1_amf -quality quality -rc cqp -qp_i %d -qp_p %d",
                     smooth_vf, w, h, crf + 4, crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v h264_amf -quality quality -rc cqp -qp_i %d -qp_p %d",
                     smooth_vf, w, h, crf, crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v hevc_amf -quality quality -profile:v %s -rc cqp -qp_i %d -qp_p %d -tag:v hvc1",
                     smooth_vf, w, h, is_sdr ? "main" : "main10", crf, crf);
        }
    } else if (backend == CF_GPU_ARC_QSV && opts->codec != CF_CODEC_PRORES10) {
        snprintf(hw_init, sizeof(hw_init), "-init_hw_device qsv=hw:%s -filter_hw_device hw", dev);
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=%s,hwupload=extra_hw_frames=64' -c:v av1_qsv -profile:v main -global_quality %d -low_power 0",
                     smooth_vf, w, h, is_sdr ? "nv12" : "p010le", crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=nv12,hwupload=extra_hw_frames=64' -c:v h264_qsv -global_quality %d -low_power 0",
                     smooth_vf, w, h, crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d,format=%s,hwupload=extra_hw_frames=64' -c:v hevc_qsv -profile:v %s -global_quality %d -low_power 0 -tag:v hvc1",
                     smooth_vf, w, h, is_sdr ? "nv12" : "p010le", is_sdr ? "main" : "main10", crf);
        }
    } else if (backend == CF_GPU_NVIDIA_NVENC && opts->codec != CF_CODEC_PRORES10) {
        if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v av1_nvenc -preset p5 -rc vbr -cq %d -pix_fmt %s",
                     smooth_vf, w, h, crf + 4, is_sdr ? "yuv420p" : "p010le");
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v h264_nvenc -preset p5 -rc vbr -cq %d -pix_fmt yuv420p",
                     smooth_vf, w, h, crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v hevc_nvenc -preset p5 -rc vbr -cq %d -profile:v %s -pix_fmt %s -tag:v hvc1",
                     smooth_vf, w, h, crf, is_sdr ? "main" : "main10", is_sdr ? "yuv420p" : "p010le");
        }
    } else if (is_android_backend(backend) && opts->codec != CF_CODEC_PRORES10) {
        build_android_mediacodec_enc(backend, opts->codec, opts->hdr_mode, w, h, crf, smooth_vf, enc_buf, sizeof(enc_buf));
    } else {
        if (opts->codec == CF_CODEC_PRORES10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v prores_ks -profile:v 3 -pix_fmt yuv422p10le",
                     smooth_vf, w, h);
        } else if (opts->codec == CF_CODEC_AV1_10) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v libsvtav1 -pix_fmt yuv420p10le -crf %d",
                     smooth_vf, w, h, crf + 4);
        } else if (opts->codec == CF_CODEC_H264) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v libx264 -pix_fmt yuv420p -crf %d -preset medium",
                     smooth_vf, w, h, crf);
        } else if (opts->hdr_mode == CF_HDR_PQ) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v libx265 -pix_fmt yuv420p10le -crf %d -preset medium -tag:v hvc1 "
                     "-x265-params \"hdr-opt=1:repeat-headers=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:"
                     "max-cll=%d,%d\"",
                     smooth_vf, w, h, crf, opts->max_cll > 0 ? opts->max_cll : 1000, opts->max_fall > 0 ? opts->max_fall : 400);
        } else if (opts->hdr_mode == CF_HDR_HLG) {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v libx265 -pix_fmt yuv420p10le -crf %d -preset medium -tag:v hvc1 "
                     "-x265-params \"colorprim=bt2020:transfer=arib-std-b67:colormatrix=bt2020nc\"",
                     smooth_vf, w, h, crf);
        } else {
            snprintf(enc_buf, sizeof(enc_buf),
                     "-vf '%sscale=%d:%d' -c:v libx264 -pix_fmt yuv420p -crf %d -preset medium",
                     smooth_vf, w, h, crf);
        }
    }

    bool has_audio = (audio_wav_path && audio_wav_path[0] && access(audio_wav_path, R_OK) == 0);
    if (has_audio) {
        snprintf(out_cmd, out_cap,
                 "%sffmpeg -y -hide_banner -loglevel error %s "
                 "-f image2pipe -vcodec %s -framerate %d -i - "
                 "-i '%s' %s %s -c:a aac -b:a 192k -ar %d -shortest -movflags +faststart '%s'",
                 env_prefix, hw_init, codec_in, fps, audio_wav_path,
                 color_flags, enc_buf, opts->sample_rate > 0 ? opts->sample_rate : 48000, opts->output_path);
    } else {
        snprintf(out_cmd, out_cap,
                 "%sffmpeg -y -hide_banner -loglevel error %s "
                 "-f image2pipe -vcodec %s -framerate %d -i - "
                 "%s %s -movflags +faststart '%s'",
                 env_prefix, hw_init, codec_in, fps,
                 color_flags, enc_buf, opts->output_path);
    }
    return 0;
}
