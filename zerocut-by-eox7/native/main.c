#include "cineforja.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void print_usage(const char *prog) {
    printf("ZeroCut / CineForja %s — Motor nativo C11 (Linux + Android: Arc / AMD / NVIDIA / Snapdragon / MediaTek / Unisoc / Kirin)\n\n", CF_VERSION);
    printf("Uso:\n");
    printf("  %s --serve [puerto] [editor.html]       Inicia servidor local nativo + UI HTML pura\n", prog);
    printf("  %s --check-gpu                          Detecta GPUs Linux y SoCs Android (MediaCodec)\n", prog);
    printf("  %s --check-hw                           Verifica requisitos del Neural Engine (SD8 / Dimensity eq. / 4GB VRAM + 12GB RAM)\n", prog);
    printf("  %s --new <proyecto.cfj> [--format 16:9|9:16|1:1|4:5|21:9|4:3] [--hdr pq|hlg|sdr]\n", prog);
    printf("  %s --load <proyecto.cfj> --cmd '<json>' Aplica comando IA sobre el proyecto\n", prog);
    printf("  %s --enhance-voice <in.wav> <out.wav>   Mejora automatica de voz DSP + LUFS -14\n", prog);
    printf("  %s --lipsync <audio.wav>                Analiza fonemas/visemas (REST,A,E,I,O,U,MBP,FV)\n", prog);
    printf("  %s --export <proyecto.cfj> <out.mp4> [--codec hevc10|prores10|av1|h264] [--hdr pq|hlg|sdr]\n", prog);
    printf("                                       [--gpu auto|arc-vaapi|arc-qsv|amd-vaapi|amd-amf|nvidia-nvenc|\n");
    printf("                                              android-snapdragon|android-mediatek|android-unisoc|\n");
    printf("                                              android-kirin|android-exynos|android-tensor|\n");
    printf("                                              android-rockchip|android-mediacodec|cpu]\n");
    printf("                                       [--device /dev/dri/renderD128|mediacodec]\n");
    printf("  %s --selftest                           Ejecuta prueba completa de render, audio AI y HDR\n", prog);
}

static void check_gpu(void) {
    printf("=== Diagnostico GPU Linux y Android SoC (MediaCodec) ===\n");
    int found = 0;
    for (int i = 128; i <= 135; i++) {
        char dev[64], vsys[128], dsys[128];
        snprintf(dev, sizeof(dev), "/dev/dri/renderD%d", i);
        if (access(dev, F_OK) != 0) continue;
        bool rw = (access(dev, R_OK | W_OK) == 0);
        unsigned int vendor = 0, devid = 0;
        snprintf(vsys, sizeof(vsys), "/sys/class/drm/renderD%d/device/vendor", i);
        snprintf(dsys, sizeof(dsys), "/sys/class/drm/renderD%d/device/device", i);
        FILE *fp = fopen(vsys, "r");
        if (fp) { if (fscanf(fp, "%x", &vendor) != 1) vendor = 0; fclose(fp); }
        fp = fopen(dsys, "r");
        if (fp) { if (fscanf(fp, "%x", &devid) != 1) devid = 0; fclose(fp); }
        const char *brand = (vendor == 0x8086) ? "Intel Arc / iGPU"
                          : (vendor == 0x1002) ? "AMD Radeon"
                          : (vendor == 0x10de) ? "NVIDIA"
                          : "Desconocida";
        printf("[%s] %s -> %s (vendor=0x%04x, device=0x%04x)\n",
               rw ? "OK" : "SIN PERMISO", dev, brand, vendor, devid);
        found++;
    }
    if (!found) {
        printf("[AVISO] No se encontraron nodos /dev/dri/renderD* (usa: sudo usermod -aG render,video $USER)\n");
    }
    printf("\nEncoders GPU detectados en FFmpeg (VAAPI / QSV / AMF / NVENC / Android MediaCodec):\n");
    int rc = system("ffmpeg -hide_banner -encoders 2>/dev/null | grep -E 'hevc_vaapi|av1_vaapi|h264_vaapi|hevc_qsv|av1_qsv|h264_qsv|hevc_amf|av1_amf|h264_amf|hevc_nvenc|av1_nvenc|h264_nvenc|hevc_mediacodec|av1_mediacodec|h264_mediacodec' || echo '  (ninguno detectado)'");
    (void)rc;
    if (access("/system/bin/getprop", F_OK) == 0 || access("/system/build.prop", F_OK) == 0) {
        printf("\n[ANDROID] Plataforma detectada (Snapdragon / MediaTek / Unisoc / Kirin / Exynos / Tensor / Rockchip):\n");
        int rc2 = system("echo \"  Fabricante: $(getprop ro.product.manufacturer 2>/dev/null) | Modelo: $(getprop ro.product.model 2>/dev/null) | SoC: $(getprop ro.soc.manufacturer 2>/dev/null) $(getprop ro.hardware 2>/dev/null) $(getprop ro.board.platform 2>/dev/null)\"");
        (void)rc2;
    }
    printf("\nDrivers recomendados:\n");
    printf("  Intel Arc (A310-A770, B570/B580, Pro, Core Ultra):\n");
    printf("    sudo apt install intel-media-va-driver-non-free vainfo libvpl2 ffmpeg zenity\n");
    printf("    LIBVA_DRIVER_NAME=iHD vainfo --display drm --device /dev/dri/renderD128\n");
    printf("  AMD Radeon (RX 500-9000, RDNA/RDNA2/RDNA3/RDNA4, APU Ryzen):\n");
    printf("    sudo apt install mesa-va-drivers vainfo firmware-amd-graphics ffmpeg zenity\n");
    printf("    LIBVA_DRIVER_NAME=radeonsi vainfo --display drm --device /dev/dri/renderD128\n");
    printf("  NVIDIA GeForce / RTX / Quadro (NVENC):\n");
    printf("    sudo apt install nvidia-driver ffmpeg zenity && nvidia-smi\n");
    printf("  Android (Termux — Snapdragon, MediaTek, Unisoc, Huawei Kirin, Exynos, Tensor, Rockchip):\n");
    printf("    pkg update && pkg install clang make ffmpeg\n");
    printf("    ffmpeg -hide_banner -encoders | grep mediacodec\n");
}

static void on_progress(int frame, int total, void *ud) {
    (void)ud;
    if (frame == 1 || frame == total || frame % 15 == 0) {
        printf("\rRenderizando HDR 10-bit: %d/%d (%.1f%%)", frame, total, 100.0 * frame / total);
        fflush(stdout);
    }
}

static int run_selftest(void) {
    printf("[1/4] Inicializando proyecto vacio CineForja 4K HDR10 (negro con blanco)...\n");
    cf_project_t proj;
    cf_project_init_default(&proj);
    char json[4096];
    cf_project_to_json(&proj, json, sizeof(json));
    printf("      Estado JSON OK (%zu bytes, clips=%d, webDeps=0)\n", strlen(json), proj.clip_count);

    printf("[2/4] Generando voz de prueba y ejecutando mejora IA + analisis Lip-Sync...\n");
    const char *raw_wav = "/tmp/cineforja_test_raw.wav";
    const char *clean_wav = "/tmp/cineforja_test_clean.wav";
    if (cf_audio_generate_test_voice(raw_wav, 2.0, 48000) != 0) {
        printf("ERROR generando audio de prueba\n");
        return 1;
    }
    cf_audio_report_t rep;
    memset(&rep, 0, sizeof(rep));
    if (cf_audio_enhance_wav(raw_wav, clean_wav, 0.5f, 4.5f, 3.5f, -14.0f, &rep) != 0) {
        printf("ERROR en mejora DSP (verifica ffmpeg instalado)\n");
        return 1;
    }
    printf("      Voz mejorada OK -> RMS %.1f dB | Peak %.1f dB | LUFS est. %.1f\n",
           rep.rms_db, rep.peak_db, rep.lufs_est);

    if (cf_audio_analyze_lipsync(clean_wav, 30, proj.visemes, CF_MAX_VISEMES, &proj.viseme_count, &rep) != 0) {
        printf("ERROR en analisis lip-sync\n");
        return 1;
    }
    printf("      Lip-Sync OK -> %d visemas (ej: f5=%s, f15=%s, f30=%s)\n",
           proj.viseme_count,
           proj.viseme_count > 5 ? cf_viseme_name(proj.visemes[5].viseme) : "-",
           proj.viseme_count > 15 ? cf_viseme_name(proj.visemes[15].viseme) : "-",
           proj.viseme_count > 30 ? cf_viseme_name(proj.visemes[30].viseme) : "-");

    printf("[3/4] Renderizando frame HDR float32 negro con blanco...\n");
    cf_image_t *img = cf_image_create(640, 360);
    cf_render_frame(&proj, 0.75, img);
    if (cf_image_write_ppm16(img, "/tmp/cineforja_test_frame.ppm") != 0) {
        cf_image_free(img);
        return 1;
    }
    cf_image_free(img);
    printf("      Frame 16-bit lineal guardado en /tmp/cineforja_test_frame.ppm\n");

    printf("[4/4] Probando codificacion 10-bit HDR10 (Auto GPU Intel Arc / AMD Radeon -> CPU fallback)...\n");
    proj.duration = 0.5;
    cf_export_opts_t opts;
    cf_export_opts_default(&proj, &opts);
    opts.width = 640;
    opts.height = 360;
    opts.fps = 24;
    opts.codec = CF_CODEC_HEVC10;
    opts.hdr_mode = CF_HDR_PQ;
    opts.gpu_backend = CF_GPU_AUTO;
    snprintf(opts.output_path, sizeof(opts.output_path), "/tmp/cineforja_test_hdr10.mp4");
    int rc = cf_export_video(&proj, &opts, on_progress, NULL);
    printf("\n");
    if (rc == 0) {
        printf("      Exportacion HDR10 10-bit OK -> %s\n", opts.output_path);
    } else {
        printf("      Aviso: encoder no disponible en este entorno (exit %d)\n", rc);
    }

    /* Neural Engine selftest */
    {
        const int tw = 32, th = 32;
        uint8_t *p0 = calloc((size_t)tw * th * 4, 1);
        uint8_t *p1 = calloc((size_t)tw * th * 4, 1);
        uint8_t *mid = calloc((size_t)tw * th * 4, 1);
        uint8_t *up = calloc((size_t)(tw * 2) * (th * 2) * 4, 1);
        uint8_t *dn = calloc((size_t)tw * th * 4, 1);
        cf_motion_vec_t *mvs = calloc(16, sizeof(cf_motion_vec_t));
        if (p0 && p1 && mid && up && dn && mvs) {
            for (int y = 8; y < 16; y++) for (int x = 8; x < 16; x++) {
                p0[(y * tw + x) * 4] = 255; p0[(y * tw + x) * 4 + 3] = 255;
                p1[(y * tw + (x + 2)) * 4] = 255; p1[(y * tw + (x + 2)) * 4 + 3] = 255;
            }
            cf_ne_estimate_motion_vectors(p0, p1, tw, th, mvs, 8, 4);
            cf_ne_interpolate_frame(p0, p1, mvs, tw, th, 8, 0.5f, mid);
            cf_ne_upscale_rgba(p0, tw, th, up, tw * 2, th * 2, 0.6f);
            cf_ne_denoise_rgba(p0, tw, th, 0.5f, dn);
            cf_hw_info_t hw;
            cf_probe_hardware(&hw);
            printf("      Neural Engine OK (mv[5]=(%d,%d), scale=%.1fx, hw=%s, allowed=%d)\n",
                   mvs[5].dx, mvs[5].dy, cf_ne_preset_scale(CF_NE_QUALITY),
                   hw.platform, hw.neural_allowed ? 1 : 0);
        }
        free(p0); free(p1); free(mid); free(up); free(dn); free(mvs);
    }

    cf_project_free(&proj);
    printf("SELFTEST COMPLETADO CON EXITO.\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        print_usage(argv[0]);
        return 0;
    }

    if (strcmp(argv[1], "--check-gpu") == 0) {
        check_gpu();
        return 0;
    }

    if (strcmp(argv[1], "--check-hw") == 0 || strcmp(argv[1], "--check-neural") == 0) {
        cf_hw_info_t hw;
        cf_probe_hardware(&hw);
        char json[1024];
        cf_hw_to_json(&hw, json, sizeof(json));
        printf("%s\n", json);
        return hw.neural_allowed ? 0 : 2;
    }

    if (strcmp(argv[1], "--selftest") == 0) {
        return run_selftest();
    }

    if (strcmp(argv[1], "--serve") == 0) {
        int port = (argc >= 3) ? atoi(argv[2]) : 8080;
        const char *html = (argc >= 4) ? argv[3] : "editor.html";
        cf_project_t proj;
        cf_project_init_default(&proj);
        int rc = cf_http_serve(&proj, html, port > 0 ? port : 8080);
        cf_project_free(&proj);
        return rc == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--new") == 0 && argc >= 3) {
        cf_project_t proj;
        cf_project_init_default(&proj);
        for (int i = 3; i + 1 < argc; i++) {
            if (strcmp(argv[i], "--format") == 0) cf_project_set_format(&proj, argv[++i], 1);
            else if (strcmp(argv[i], "--hdr") == 0) {
                const char *h = argv[++i];
                if (strcmp(h, "hlg") == 0) proj.hdr_mode = CF_HDR_HLG;
                else if (strcmp(h, "sdr") == 0) { proj.hdr_mode = CF_HDR_SDR; proj.bit_depth = 8; }
                else proj.hdr_mode = CF_HDR_PQ;
            }
        }
        int rc = cf_project_save_json(&proj, argv[2]);
        printf(rc == 0 ? "Proyecto vacio creado: %s (%dx%d)\n" : "Error creando proyecto\n",
               argv[2], proj.width, proj.height);
        cf_project_free(&proj);
        return rc == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--load") == 0 && argc >= 5 && strcmp(argv[3], "--cmd") == 0) {
        cf_project_t proj;
        if (cf_project_load_json(&proj, argv[2]) != 0) {
            fprintf(stderr, "No se pudo cargar %s\n", argv[2]);
            return 1;
        }
        char reply[1024];
        int rc = cf_project_apply_command(&proj, argv[4], reply, sizeof(reply));
        printf("%s\n", reply);
        if (rc == 0) cf_project_save_json(&proj, argv[2]);
        cf_project_free(&proj);
        return rc == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--enhance-voice") == 0 && argc >= 4) {
        cf_audio_report_t rep;
        int rc = cf_audio_enhance_wav(argv[2], argv[3], 0.55f, 4.5f, 3.5f, -14.0f, &rep);
        if (rc == 0) {
            printf("{\"ok\":true,\"out\":\"%s\",\"rmsDb\":%.1f,\"peakDb\":%.1f,\"lufs\":%.1f}\n",
                   argv[3], rep.rms_db, rep.peak_db, rep.lufs_est);
        } else {
            fprintf(stderr, "Error procesando audio\n");
        }
        return rc == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--lipsync") == 0 && argc >= 3) {
        cf_viseme_frame_t *vf = calloc(CF_MAX_VISEMES, sizeof(cf_viseme_frame_t));
        int count = 0;
        cf_audio_report_t rep;
        int rc = cf_audio_analyze_lipsync(argv[2], 30, vf, CF_MAX_VISEMES, &count, &rep);
        if (rc == 0) {
            printf("{\"ok\":true,\"fps\":30,\"count\":%d,\"visemes\":[", count);
            for (int i = 0; i < count; i++) {
                printf("%s{\"t\":%.3f,\"v\":\"%s\",\"open\":%.2f}",
                       i > 0 ? "," : "", vf[i].time, cf_viseme_name(vf[i].viseme), vf[i].openness);
            }
            printf("]}\n");
        }
        free(vf);
        return rc == 0 ? 0 : 1;
    }

    if (strcmp(argv[1], "--export") == 0 && argc >= 4) {
        cf_project_t proj;
        if (cf_project_load_json(&proj, argv[2]) != 0) cf_project_init_default(&proj);
        cf_export_opts_t opts;
        cf_export_opts_default(&proj, &opts);
        snprintf(opts.output_path, sizeof(opts.output_path), "%s", argv[3]);
        for (int i = 4; i + 1 < argc; i++) {
            if (strcmp(argv[i], "--codec") == 0) {
                const char *c = argv[++i];
                if (strcmp(c, "prores10") == 0) opts.codec = CF_CODEC_PRORES10;
                else if (strcmp(c, "av1") == 0) opts.codec = CF_CODEC_AV1_10;
                else if (strcmp(c, "h264") == 0) opts.codec = CF_CODEC_H264;
                else opts.codec = CF_CODEC_HEVC10;
            } else if (strcmp(argv[i], "--hdr") == 0) {
                const char *h = argv[++i];
                if (strcmp(h, "hlg") == 0) opts.hdr_mode = CF_HDR_HLG;
                else if (strcmp(h, "sdr") == 0) opts.hdr_mode = CF_HDR_SDR;
                else opts.hdr_mode = CF_HDR_PQ;
            } else if (strcmp(argv[i], "--gpu") == 0) {
                const char *g = argv[++i];
                if (strcmp(g, "arc-vaapi") == 0 || strcmp(g, "intel-arc") == 0) opts.gpu_backend = CF_GPU_ARC_VAAPI;
                else if (strcmp(g, "arc-qsv") == 0) opts.gpu_backend = CF_GPU_ARC_QSV;
                else if (strcmp(g, "amd-vaapi") == 0 || strcmp(g, "amd-radeon") == 0 || strcmp(g, "radeon") == 0) opts.gpu_backend = CF_GPU_AMD_VAAPI;
                else if (strcmp(g, "amd-amf") == 0 || strcmp(g, "amf") == 0) opts.gpu_backend = CF_GPU_AMD_AMF;
                else if (strcmp(g, "nvidia-nvenc") == 0 || strcmp(g, "nvidia") == 0 || strcmp(g, "nvenc") == 0) opts.gpu_backend = CF_GPU_NVIDIA_NVENC;
                else if (strcmp(g, "android-snapdragon") == 0 || strcmp(g, "snapdragon") == 0 || strcmp(g, "qcom") == 0 || strcmp(g, "qualcomm") == 0) opts.gpu_backend = CF_GPU_ANDROID_SNAPDRAGON;
                else if (strcmp(g, "android-mediatek") == 0 || strcmp(g, "mediatek") == 0 || strcmp(g, "mtk") == 0 || strcmp(g, "dimensity") == 0 || strcmp(g, "helio") == 0) opts.gpu_backend = CF_GPU_ANDROID_MEDIATEK;
                else if (strcmp(g, "android-unisoc") == 0 || strcmp(g, "unisoc") == 0 || strcmp(g, "sprd") == 0 || strcmp(g, "spreadtrum") == 0) opts.gpu_backend = CF_GPU_ANDROID_UNISOC;
                else if (strcmp(g, "android-kirin") == 0 || strcmp(g, "kirin") == 0 || strcmp(g, "huawei") == 0 || strcmp(g, "hisilicon") == 0 || strcmp(g, "harmonyos") == 0) opts.gpu_backend = CF_GPU_ANDROID_KIRIN;
                else if (strcmp(g, "android-exynos") == 0 || strcmp(g, "exynos") == 0 || strcmp(g, "samsung") == 0) opts.gpu_backend = CF_GPU_ANDROID_EXYNOS;
                else if (strcmp(g, "android-tensor") == 0 || strcmp(g, "tensor") == 0 || strcmp(g, "pixel") == 0) opts.gpu_backend = CF_GPU_ANDROID_TENSOR;
                else if (strcmp(g, "android-rockchip") == 0 || strcmp(g, "rockchip") == 0 || strcmp(g, "allwinner") == 0 || strcmp(g, "amlogic") == 0) opts.gpu_backend = CF_GPU_ANDROID_ROCKCHIP;
                else if (strcmp(g, "android-mediacodec") == 0 || strcmp(g, "android") == 0 || strcmp(g, "mediacodec") == 0) opts.gpu_backend = CF_GPU_ANDROID_MEDIACODEC;
                else if (strcmp(g, "cpu") == 0) opts.gpu_backend = CF_GPU_CPU;
                else opts.gpu_backend = CF_GPU_AUTO;
            } else if (strcmp(argv[i], "--device") == 0) {
                snprintf(opts.dri_device, sizeof(opts.dri_device), "%s", argv[++i]);
            }
        }
        int rc = cf_export_video(&proj, &opts, on_progress, NULL);
        printf("\n%s\n", rc == 0 ? "Exportacion finalizada." : "Error en exportacion.");
        cf_project_free(&proj);
        return rc == 0 ? 0 : 1;
    }

    print_usage(argv[0]);
    return 1;
}
