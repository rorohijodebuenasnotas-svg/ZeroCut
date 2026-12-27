#include "cineforja.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void str_lower(const char *src, char *dst, size_t cap) {
    size_t i = 0;
    if (!dst || cap == 0) return;
    while (src && src[i] && i + 1 < cap) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
}

static void trim_crlf(char *s) {
    if (!s) return;
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
}

static void read_first_line(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    if (!fgets(out, (int)cap, fp)) out[0] = '\0';
    fclose(fp);
    trim_crlf(out);
}

static void run_cmd_first_line(const char *cmd, char *out, size_t cap) {
    out[0] = '\0';
    FILE *fp = popen(cmd, "r");
    if (!fp) return;
    if (!fgets(out, (int)cap, fp)) out[0] = '\0';
    (void)pclose(fp);
    trim_crlf(out);
}

static uint32_t probe_system_ram_mb(void) {
    FILE *fp = fopen("/proc/meminfo", "r");
    if (!fp) return 0;
    char line[256];
    uint64_t kb = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strncmp(line, "MemTotal:", 9) == 0) {
            unsigned long long v = 0;
            if (sscanf(line + 9, "%llu", &v) == 1) kb = (uint64_t)v;
            break;
        }
    }
    fclose(fp);
    return (uint32_t)(kb / 1024ULL);
}

static uint32_t intel_arc_vram_from_devid(unsigned int devid, const char **out_name) {
    /* Alchemist DG2 + Battlemage BMG + Arc Pro */
    switch (devid) {
        case 0x56a0: if (out_name) *out_name = "Intel Arc A770"; return 8192;
        case 0x56a1: if (out_name) *out_name = "Intel Arc A750"; return 8192;
        case 0x56a2: if (out_name) *out_name = "Intel Arc A580"; return 8192;
        case 0x56a5: if (out_name) *out_name = "Intel Arc A380"; return 6144;
        case 0x56a6: if (out_name) *out_name = "Intel Arc A310"; return 4096;
        case 0x56b0: if (out_name) *out_name = "Intel Arc Pro A30M"; return 4096;
        case 0x56b1: if (out_name) *out_name = "Intel Arc Pro A40/A50"; return 6144;
        case 0x56b2: if (out_name) *out_name = "Intel Arc Pro A60"; return 12288;
        case 0x56b3: if (out_name) *out_name = "Intel Arc Pro A60M"; return 8192;
        case 0x5690: if (out_name) *out_name = "Intel Arc A770M"; return 16384;
        case 0x5691: if (out_name) *out_name = "Intel Arc A730M"; return 12288;
        case 0x5692: if (out_name) *out_name = "Intel Arc A550M"; return 8192;
        case 0x5693: if (out_name) *out_name = "Intel Arc A370M"; return 4096;
        case 0x5694: if (out_name) *out_name = "Intel Arc A350M"; return 4096;
        case 0xe20b: if (out_name) *out_name = "Intel Arc B580"; return 12288;
        case 0xe20c: if (out_name) *out_name = "Intel Arc B570"; return 10240;
        default: return 0;
    }
}

static bool is_android_snapdragon8(const char *s_low, const char **tier_out) {
    /* Qualcomm Snapdragon 8 series: 865/870/888/8 Gen 1-3/8s Gen 3/8 Elite */
    const char *hits[] = {
        "sm8750", "8 elite", "8gen4", "8 gen 4",
        "sm8650", "8gen3", "8 gen 3",
        "sm8635", "8s gen 3", "8sgen3",
        "sm8550", "8gen2", "8 gen 2",
        "sm8475", "8+ gen 1", "8+gen1", "8 plus gen 1",
        "sm8450", "8gen1", "8 gen 1",
        "sm8350", "sd888", "snapdragon 888", "lahaina",
        "sm8250", "sd865", "sd870", "kona",
        "taro", "kalama", "pineapple", "sun", "cliffs",
        "adreno 830", "adreno 750", "adreno 740", "adreno 735", "adreno 730",
        "adreno 660", "adreno 650", NULL
    };
    for (int i = 0; hits[i]; i++) {
        if (strstr(s_low, hits[i]) != NULL) {
            if (tier_out) *tier_out = "Snapdragon 8";
            return true;
        }
    }
    return false;
}

static bool is_android_mtk_equiv(const char *s_low, const char **tier_out) {
    /* MediaTek Dimensity flagship equivalent to Snapdragon 8 (8100/8200/8300/8400/9000/9200/9300/9400) */
    const char *hits[] = {
        "mt6991", "dimensity 9400", "dimensity9400",
        "mt6989", "dimensity 9300", "dimensity9300",
        "mt6985", "dimensity 9200", "dimensity9200",
        "mt6983", "dimensity 9000", "dimensity9000",
        "mt6899", "dimensity 8400", "dimensity8400",
        "mt6897", "dimensity 8300", "dimensity8300",
        "mt6896", "dimensity 8200", "dimensity8200",
        "mt6895", "dimensity 8100", "dimensity8100",
        "immortalis-g925", "immortalis-g720", "immortalis-g715",
        "mali-g720", "mali-g715", "mali-g710", NULL
    };
    for (int i = 0; hits[i]; i++) {
        if (strstr(s_low, hits[i]) != NULL) {
            if (tier_out) *tier_out = "MediaTek Dimensity (eq. SD8)";
            return true;
        }
    }
    return false;
}

void cf_probe_hardware(cf_hw_info_t *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    out->ram_mb = probe_system_ram_mb();

    bool is_android = (access("/system/bin/getprop", F_OK) == 0 ||
                       access("/system/build.prop", F_OK) == 0 ||
                       getenv("TERMUX_VERSION") != NULL);

    if (is_android) {
        snprintf(out->platform, sizeof(out->platform), "android");
        char soc_model[128] = "", hw[128] = "", plat[128] = "", model[128] = "", mfg[128] = "";
        run_cmd_first_line("getprop ro.soc.model 2>/dev/null", soc_model, sizeof(soc_model));
        run_cmd_first_line("getprop ro.hardware 2>/dev/null", hw, sizeof(hw));
        run_cmd_first_line("getprop ro.board.platform 2>/dev/null", plat, sizeof(plat));
        run_cmd_first_line("getprop ro.product.model 2>/dev/null", model, sizeof(model));
        run_cmd_first_line("getprop ro.soc.manufacturer 2>/dev/null", mfg, sizeof(mfg));

        snprintf(out->soc, sizeof(out->soc), "%s %s %s", mfg, soc_model[0] ? soc_model : plat, hw);
        trim_crlf(out->soc);
        snprintf(out->gpu, sizeof(out->gpu), "%s", model[0] ? model : "Android GPU/NPU");

        char combined[512], comb_low[512];
        snprintf(combined, sizeof(combined), "%s %s %s %s %s", mfg, soc_model, hw, plat, model);
        str_lower(combined, comb_low, sizeof(comb_low));

        const char *tier = NULL;
        if (is_android_snapdragon8(comb_low, &tier) || is_android_mtk_equiv(comb_low, &tier)) {
            out->neural_allowed = true;
            snprintf(out->tier, sizeof(out->tier), "%s", tier);
            snprintf(out->reason, sizeof(out->reason),
                     "Hardware verificado (%s): Neural Engine desbloqueado.", tier);
        } else {
            out->neural_allowed = false;
            snprintf(out->tier, sizeof(out->tier), "Basico");
            snprintf(out->reason, sizeof(out->reason),
                     "Bloqueado en Android: requiere Snapdragon 8 o MediaTek equivalente (Dimensity 8100+/9000+). Detectado: %s.",
                     out->soc[0] ? out->soc : "SoC no compatible");
        }
        return;
    }

    /* PC / Linux */
    snprintf(out->platform, sizeof(out->platform), "pc");
    snprintf(out->soc, sizeof(out->soc), "PC Linux");
    snprintf(out->gpu, sizeof(out->gpu), "No detectada");

    uint32_t best_vram = 0;
    char best_gpu[160] = "No detectada";

    /* 1) Check NVIDIA via nvidia-smi */
    char nv_line[256];
    run_cmd_first_line("nvidia-smi --query-gpu=name,memory.total --format=csv,noheader,nounits 2>/dev/null",
                       nv_line, sizeof(nv_line));
    if (nv_line[0]) {
        char *comma = strrchr(nv_line, ',');
        if (comma) {
            uint32_t mb = (uint32_t)strtoul(comma + 1, NULL, 10);
            *comma = '\0';
            trim_crlf(nv_line);
            if (mb >= best_vram) {
                best_vram = mb;
                snprintf(best_gpu, sizeof(best_gpu), "%s", nv_line);
            }
        }
    }

    /* 2) Scan DRM render nodes (AMD / Intel Arc / fallback NVIDIA) */
    for (int i = 128; i <= 135; i++) {
        char dev_node[64], vsys[128], dsys[128], vram_sys[160], buf[128];
        snprintf(dev_node, sizeof(dev_node), "/dev/dri/renderD%d", i);
        if (access(dev_node, F_OK) != 0) continue;

        unsigned int vendor = 0, devid = 0;
        snprintf(vsys, sizeof(vsys), "/sys/class/drm/renderD%d/device/vendor", i);
        snprintf(dsys, sizeof(dsys), "/sys/class/drm/renderD%d/device/device", i);
        read_first_line(vsys, buf, sizeof(buf));
        if (buf[0]) (void)sscanf(buf, "%x", &vendor);
        read_first_line(dsys, buf, sizeof(buf));
        if (buf[0]) (void)sscanf(buf, "%x", &devid);

        uint32_t vram_mb = 0;
        const char *name = (vendor == 0x8086) ? "Intel GPU" :
                           (vendor == 0x1002) ? "AMD Radeon" :
                           (vendor == 0x10de) ? "NVIDIA GPU" : "GPU DRM";

        /* AMD exact VRAM from sysfs */
        snprintf(vram_sys, sizeof(vram_sys), "/sys/class/drm/renderD%d/device/mem_info_vram_total", i);
        read_first_line(vram_sys, buf, sizeof(buf));
        if (buf[0]) {
            unsigned long long bytes = strtoull(buf, NULL, 10);
            vram_mb = (uint32_t)(bytes / (1024ULL * 1024ULL));
        }

        /* Intel Arc PCI device ID table */
        if (vendor == 0x8086) {
            const char *arc_name = NULL;
            uint32_t arc_mb = intel_arc_vram_from_devid(devid, &arc_name);
            if (arc_mb > 0 && arc_mb > vram_mb) vram_mb = arc_mb;
            if (arc_name) name = arc_name;
        }

        if (vram_mb > best_vram || (best_vram == 0 && strcmp(best_gpu, "No detectada") == 0)) {
            best_vram = vram_mb;
            snprintf(best_gpu, sizeof(best_gpu), "%s (0x%04x)", name, devid);
        }
    }

    out->vram_mb = best_vram;
    snprintf(out->gpu, sizeof(out->gpu), "%s", best_gpu);

    bool vram_ok = (out->vram_mb >= CF_NE_MIN_VRAM_MB);
    bool ram_ok = (out->ram_mb >= CF_NE_MIN_RAM_MB);
    out->neural_allowed = vram_ok && ram_ok;

    if (out->neural_allowed) {
        snprintf(out->tier, sizeof(out->tier), "PC Pro");
        snprintf(out->reason, sizeof(out->reason),
                 "Hardware verificado: %u MB VRAM y %u MB RAM (minimo 4 GB VRAM / 12 GB RAM).",
                 out->vram_mb, out->ram_mb);
    } else {
        snprintf(out->tier, sizeof(out->tier), "Limitado");
        snprintf(out->reason, sizeof(out->reason),
                 "Bloqueado en PC: requiere minimo 4 GB VRAM (4096 MB) y 12 GB RAM (12288 MB). Detectado: %u MB VRAM y %u MB RAM.",
                 out->vram_mb, out->ram_mb);
    }
}

void cf_hw_to_json(const cf_hw_info_t *hw, char *buf, size_t cap) {
    if (!hw || !buf || cap == 0) return;
    const char *ok = hw->neural_allowed ? "true" : "false";
    snprintf(buf, cap,
        "{\"ok\":true,\"source\":\"native-c11\",\"platform\":\"%s\",\"soc\":\"%s\","
        "\"gpu\":\"%s\",\"tier\":\"%s\",\"vramMb\":%u,\"ramMb\":%u,"
        "\"minVramMb\":%u,\"minRamMb\":%u,\"neuralAllowed\":%s,\"reason\":\"%s\","
        "\"features\":{\"upscale\":%s,\"framegen\":%s,\"opticalFlow\":%s,\"denoise\":%s,\"smartCutout\":%s}}",
        hw->platform, hw->soc, hw->gpu, hw->tier, hw->vram_mb, hw->ram_mb,
        CF_NE_MIN_VRAM_MB, CF_NE_MIN_RAM_MB, ok, hw->reason,
        ok, ok, ok, ok, ok);
}

/* ================= NEURAL ENGINE CORE (Pinguino-azul style) ================= */

float cf_ne_preset_scale(cf_ne_preset_t preset) {
    switch (preset) {
        case CF_NE_ULTRA_QUALITY:    return 1.3f;
        case CF_NE_QUALITY:          return 1.5f;
        case CF_NE_BALANCED:         return 1.7f;
        case CF_NE_PERFORMANCE:      return 2.0f;
        case CF_NE_ULTRA_PERF:       return 3.0f;
        default:                     return 1.5f;
    }
}

static inline uint8_t clamp_u8_i(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

static inline int luma_at(const uint8_t *rgba, int w, int h, int x, int y) {
    if (x < 0) x = 0; else if (x >= w) x = w - 1;
    if (y < 0) y = 0; else if (y >= h) y = h - 1;
    size_t i = ((size_t)y * (size_t)w + (size_t)x) * 4;
    return (rgba[i] * 77 + rgba[i + 1] * 150 + rgba[i + 2] * 29) >> 8;
}

/* 8x8 Macroblock SAD optical-flow motion vector estimation (inspired by sx_estimate_motion_vectors) */
void cf_ne_estimate_motion_vectors(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                                   int width, int height, cf_motion_vec_t *out_mvs,
                                   int block_size, int search_radius) {
    if (!prev_rgba || !curr_rgba || !out_mvs || width <= 0 || height <= 0) return;
    if (block_size < 4) block_size = 8;
    if (search_radius < 1) search_radius = 6;
    int bx_count = (width + block_size - 1) / block_size;
    int by_count = (height + block_size - 1) / block_size;

    for (int by = 0; by < by_count; by++) {
        int y0 = by * block_size;
        for (int bx = 0; bx < bx_count; bx++) {
            int x0 = bx * block_size;
            int best_dx = 0, best_dy = 0;
            int best_sad = 0x7fffffff;

            for (int dy = -search_radius; dy <= search_radius; dy += 2) {
                for (int dx = -search_radius; dx <= search_radius; dx += 2) {
                    int sad = 0;
                    for (int py = 0; py < block_size; py += 2) {
                        int cy = y0 + py;
                        int ry = cy + dy;
                        if (cy >= height || ry < 0 || ry >= height) continue;
                        for (int px = 0; px < block_size; px += 2) {
                            int cx = x0 + px;
                            int rx = cx + dx;
                            if (cx >= width || rx < 0 || rx >= width) continue;
                            int d = luma_at(curr_rgba, width, height, cx, cy) -
                                    luma_at(prev_rgba, width, height, rx, ry);
                            sad += (d < 0 ? -d : d);
                        }
                    }
                    if (sad < best_sad) { best_sad = sad; best_dx = dx; best_dy = dy; }
                }
            }
            cf_motion_vec_t mv = { (int16_t)best_dx, (int16_t)best_dy };
            out_mvs[by * bx_count + bx] = mv;
        }
    }
}

/* Edge-directed neural-style super-resolution upscale + adaptive sharpening */
void cf_ne_upscale_rgba(const uint8_t *in_rgba, int in_w, int in_h,
                        uint8_t *out_rgba, int out_w, int out_h, float sharpness) {
    if (!in_rgba || !out_rgba || in_w <= 0 || in_h <= 0 || out_w <= 0 || out_h <= 0) return;
    if (sharpness < 0.0f) sharpness = 0.0f;
    if (sharpness > 2.0f) sharpness = 2.0f;

    float sx = (float)in_w / (float)out_w;
    float sy = (float)in_h / (float)out_h;

    for (int y = 0; y < out_h; y++) {
        float fy = (y + 0.5f) * sy - 0.5f;
        int y0 = (int)floorf(fy);
        float ty = fy - y0;
        int y1 = y0 + 1;
        if (y0 < 0) y0 = 0; else if (y0 >= in_h) y0 = in_h - 1;
        if (y1 < 0) y1 = 0; else if (y1 >= in_h) y1 = in_h - 1;

        for (int x = 0; x < out_w; x++) {
            float fx = (x + 0.5f) * sx - 0.5f;
            int x0 = (int)floorf(fx);
            float tx = fx - x0;
            int x1 = x0 + 1;
            if (x0 < 0) x0 = 0; else if (x0 >= in_w) x0 = in_w - 1;
            if (x1 < 0) x1 = 0; else if (x1 >= in_w) x1 = in_w - 1;

            const uint8_t *p00 = in_rgba + ((size_t)y0 * in_w + x0) * 4;
            const uint8_t *p10 = in_rgba + ((size_t)y0 * in_w + x1) * 4;
            const uint8_t *p01 = in_rgba + ((size_t)y1 * in_w + x0) * 4;
            const uint8_t *p11 = in_rgba + ((size_t)y1 * in_w + x1) * 4;

            uint8_t *dst = out_rgba + ((size_t)y * out_w + x) * 4;
            for (int c = 0; c < 4; c++) {
                float top = p00[c] + (p10[c] - p00[c]) * tx;
                float bot = p01[c] + (p11[c] - p01[c]) * tx;
                float val = top + (bot - top) * ty;
                if (c < 3 && sharpness > 0.01f) {
                    float avg = 0.25f * (p00[c] + p10[c] + p01[c] + p11[c]);
                    val += (val - avg) * sharpness * 1.4f;
                }
                dst[c] = clamp_u8_i((int)lroundf(val));
            }
        }
    }
}

/* Motion-compensated bidirectional Frame Generation (inspired by sx_xess_interpolate_frame) */
void cf_ne_interpolate_frame(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                             const cf_motion_vec_t *mvs, int width, int height,
                             int block_size, float alpha, uint8_t *out_rgba) {
    if (!prev_rgba || !curr_rgba || !mvs || !out_rgba || width <= 0 || height <= 0) return;
    if (block_size < 4) block_size = 8;
    if (alpha < 0.0f) alpha = 0.0f; else if (alpha > 1.0f) alpha = 1.0f;
    int bx_count = (width + block_size - 1) / block_size;
    float inv_a = 1.0f - alpha;

    for (int y = 0; y < height; y++) {
        int by = y / block_size;
        for (int x = 0; x < width; x++) {
            int bx = x / block_size;
            cf_motion_vec_t mv = mvs[by * bx_count + bx];
            int px = x + (int)lroundf((float)mv.dx * alpha);
            int py = y + (int)lroundf((float)mv.dy * alpha);
            int cx = x - (int)lroundf((float)mv.dx * inv_a);
            int cy = y - (int)lroundf((float)mv.dy * inv_a);
            if (px < 0) px = 0; else if (px >= width) px = width - 1;
            if (py < 0) py = 0; else if (py >= height) py = height - 1;
            if (cx < 0) cx = 0; else if (cx >= width) cx = width - 1;
            if (cy < 0) cy = 0; else if (cy >= height) cy = height - 1;

            const uint8_t *p = prev_rgba + ((size_t)py * width + px) * 4;
            const uint8_t *c = curr_rgba + ((size_t)cy * width + cx) * 4;
            uint8_t *dst = out_rgba + ((size_t)y * width + x) * 4;
            for (int k = 0; k < 4; k++) {
                dst[k] = clamp_u8_i((int)lroundf((float)p[k] * inv_a + (float)c[k] * alpha));
            }
        }
    }
}

/* Edge-preserving bilateral neural denoise */
void cf_ne_denoise_rgba(const uint8_t *in_rgba, int width, int height,
                        float strength, uint8_t *out_rgba) {
    if (!in_rgba || !out_rgba || width <= 0 || height <= 0) return;
    if (strength < 0.0f) strength = 0.0f; else if (strength > 1.0f) strength = 1.0f;
    float sigma_c = 12.0f + strength * 58.0f;
    float inv_sc2 = 1.0f / (2.0f * sigma_c * sigma_c);

    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            const uint8_t *ctr = in_rgba + ((size_t)y * width + x) * 4;
            float sum[3] = { 0, 0, 0 }, wsum = 0.0f;
            for (int dy = -1; dy <= 1; dy++) {
                int ny = y + dy;
                if (ny < 0) ny = 0; else if (ny >= height) ny = height - 1;
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx;
                    if (nx < 0) nx = 0; else if (nx >= width) nx = width - 1;
                    const uint8_t *nb = in_rgba + ((size_t)ny * width + nx) * 4;
                    float dr = (float)nb[0] - (float)ctr[0];
                    float dg = (float)nb[1] - (float)ctr[1];
                    float db = (float)nb[2] - (float)ctr[2];
                    float w = expf(-(dr * dr + dg * dg + db * db) * inv_sc2);
                    sum[0] += nb[0] * w;
                    sum[1] += nb[1] * w;
                    sum[2] += nb[2] * w;
                    wsum += w;
                }
            }
            uint8_t *dst = out_rgba + ((size_t)y * width + x) * 4;
            dst[0] = clamp_u8_i((int)lroundf(sum[0] / wsum));
            dst[1] = clamp_u8_i((int)lroundf(sum[1] / wsum));
            dst[2] = clamp_u8_i((int)lroundf(sum[2] / wsum));
            dst[3] = ctr[3];
        }
    }
}
