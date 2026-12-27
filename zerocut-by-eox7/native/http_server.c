#include "cineforja.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define CF_MAX_HTTP_BODY (32 * 1024 * 1024)
#define CF_STREAM_AUDIO_WAV "/tmp/cineforja_stream_audio.wav"
#define CF_WHISPER_RAW "/tmp/cineforja_whisper_raw.bin"
#define CF_WHISPER_WAV "/tmp/cineforja_whisper_16k.wav"
#define CF_WHISPER_OUT "/tmp/cineforja_whisper_out"

typedef struct {
    FILE *pipe;
    char output_path[CF_MAX_PATH];
    char backend[32];
    int width;
    int height;
    int fps;
    int frames;
    bool has_audio;
} cf_stream_session_t;

static void send_http_response(int fd, const char *status, const char *content_type,
                               const char *body, size_t body_len, bool head_only) {
    char header[512];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS, HEAD\r\n"
        "Access-Control-Allow-Headers: Content-Type, X-Frame-Index\r\n"
        "Connection: close\r\n\r\n",
        status, content_type, body_len);
    size_t sent = 0;
    while (sent < (size_t)hlen) {
        ssize_t w = write(fd, header + sent, (size_t)hlen - sent);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        sent += (size_t)w;
    }
    if (head_only) return;
    sent = 0;
    while (body && sent < body_len) {
        ssize_t w = write(fd, body + sent, body_len - sent);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return;
        sent += (size_t)w;
    }
}

static void send_http_response_full(int fd, const char *status, const char *content_type,
                                    const char *body, size_t body_len) {
    send_http_response(fd, status, content_type, body, body_len, false);
}

static char *read_file_all(const char *path, size_t *out_len) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz <= 0) { fclose(fp); return NULL; }
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(fp); return NULL; }
    size_t got = fread(buf, 1, (size_t)sz, fp);
    buf[got] = '\0';
    fclose(fp);
    *out_len = got;
    return buf;
}

static void json_escape_str(const char *src, char *dst, size_t dst_sz) {
    if (!dst || dst_sz == 0) return;
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 2 < dst_sz; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c == '\n') {
            dst[j++] = '\\';
            dst[j++] = 'n';
        } else if (c == '\r') {
            dst[j++] = '\\';
            dst[j++] = 'r';
        } else if (c == '\t') {
            dst[j++] = '\\';
            dst[j++] = 't';
        } else if (c >= 0x20) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

static bool json_get_str(const char *json, const char *key, char *out, size_t out_sz) {
    if (!json || !key || !out || out_sz == 0) return false;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return false;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != '"') return false;
    p++;
    size_t j = 0;
    while (*p && *p != '"' && j + 1 < out_sz) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') out[j++] = '\n';
            else if (*p == 'r') out[j++] = '\r';
            else if (*p == 't') out[j++] = '\t';
            else out[j++] = *p;
            p++;
        } else {
            out[j++] = *p++;
        }
    }
    out[j] = '\0';
    return true;
}

static int json_get_int(const char *json, const char *key, int fallback) {
    if (!json || !key) return fallback;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return fallback;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    char *end = NULL;
    long v = strtol(p, &end, 10);
    return (end != p) ? (int)v : fallback;
}

static double json_get_double(const char *json, const char *key, double fallback) {
    if (!json || !key) return fallback;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return fallback;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    char *end = NULL;
    double v = strtod(p, &end);
    return (end != p) ? v : fallback;
}

static bool json_get_bool(const char *json, const char *key, bool fallback) {
    if (!json || !key) return fallback;
    char pat[128];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return fallback;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (*p != ':') return fallback;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return fallback;
}

static bool is_safe_path(const char *p) {
    if (!p || !p[0]) return false;
    for (size_t i = 0; p[i]; i++) {
        unsigned char c = (unsigned char)p[i];
        if (c < 0x20 || c == '\'' || c == '"' || c == '`' || c == '$' ||
            c == ';' || c == '|' || c == '&' || c == '>' || c == '<') {
            return false;
        }
    }
    return true;
}

static bool is_safe_lang(const char *s) {
    if (!s || !s[0]) return false;
    for (size_t i = 0; s[i]; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!isalnum(c) && c != '-' && c != '_') return false;
    }
    return true;
}

static void url_decode(const char *src, char *dst, size_t dst_sz) {
    size_t j = 0;
    for (size_t i = 0; src && src[i] && j + 1 < dst_sz; i++) {
        if (src[i] == '%' && isxdigit((unsigned char)src[i + 1]) && isxdigit((unsigned char)src[i + 2])) {
            char hex[3] = { src[i + 1], src[i + 2], '\0' };
            dst[j++] = (char)strtol(hex, NULL, 16);
            i += 2;
        } else if (src[i] == '+') {
            dst[j++] = ' ';
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
}

static bool query_get_param(const char *query, const char *key, char *out, size_t out_sz) {
    if (!query || !key || !out || out_sz == 0) return false;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            p += klen + 1;
            char raw[1024];
            size_t i = 0;
            while (*p && *p != '&' && i + 1 < sizeof(raw)) raw[i++] = *p++;
            raw[i] = '\0';
            url_decode(raw, out, out_sz);
            return true;
        }
        while (*p && *p != '&') p++;
        if (*p == '&') p++;
    }
    return false;
}

static void ensure_parent_dir(const char *filepath) {
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    char *slash = strrchr(tmp, '/');
    if (!slash || slash == tmp) return;
    *slash = '\0';
    for (char *p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(tmp, 0755);
            *p = '/';
        }
    }
    (void)mkdir(tmp, 0755);
}

static bool has_cmd(const char *name) {
    if (!is_safe_path(name)) return false;
    char cmd[512];
    snprintf(cmd, sizeof(cmd), "command -v '%s' >/dev/null 2>&1", name);
    return system(cmd) == 0;
}

static bool check_executable_path(const char *bin) {
    if (!bin || !bin[0] || !is_safe_path(bin)) return false;
    if (strchr(bin, '/')) return access(bin, X_OK) == 0;
    return has_cmd(bin);
}

static cf_gpu_backend_t parse_gpu_name(const char *gpu_s) {
    if (!gpu_s || !gpu_s[0]) return CF_GPU_AUTO;
    if (strcmp(gpu_s, "arc-vaapi") == 0 || strcmp(gpu_s, "intel-arc") == 0) return CF_GPU_ARC_VAAPI;
    if (strcmp(gpu_s, "arc-qsv") == 0) return CF_GPU_ARC_QSV;
    if (strcmp(gpu_s, "amd-vaapi") == 0 || strcmp(gpu_s, "amd-radeon") == 0 || strcmp(gpu_s, "radeon") == 0) return CF_GPU_AMD_VAAPI;
    if (strcmp(gpu_s, "amd-amf") == 0 || strcmp(gpu_s, "amf") == 0) return CF_GPU_AMD_AMF;
    if (strcmp(gpu_s, "nvidia-nvenc") == 0 || strcmp(gpu_s, "nvidia") == 0 || strcmp(gpu_s, "nvenc") == 0) return CF_GPU_NVIDIA_NVENC;
    if (strcmp(gpu_s, "android-snapdragon") == 0 || strcmp(gpu_s, "snapdragon") == 0 || strcmp(gpu_s, "qcom") == 0 || strcmp(gpu_s, "qualcomm") == 0) return CF_GPU_ANDROID_SNAPDRAGON;
    if (strcmp(gpu_s, "android-mediatek") == 0 || strcmp(gpu_s, "mediatek") == 0 || strcmp(gpu_s, "mtk") == 0 || strcmp(gpu_s, "dimensity") == 0 || strcmp(gpu_s, "helio") == 0) return CF_GPU_ANDROID_MEDIATEK;
    if (strcmp(gpu_s, "android-unisoc") == 0 || strcmp(gpu_s, "unisoc") == 0 || strcmp(gpu_s, "sprd") == 0 || strcmp(gpu_s, "spreadtrum") == 0) return CF_GPU_ANDROID_UNISOC;
    if (strcmp(gpu_s, "android-kirin") == 0 || strcmp(gpu_s, "kirin") == 0 || strcmp(gpu_s, "huawei") == 0 || strcmp(gpu_s, "hisilicon") == 0 || strcmp(gpu_s, "harmonyos") == 0) return CF_GPU_ANDROID_KIRIN;
    if (strcmp(gpu_s, "android-exynos") == 0 || strcmp(gpu_s, "exynos") == 0 || strcmp(gpu_s, "samsung") == 0) return CF_GPU_ANDROID_EXYNOS;
    if (strcmp(gpu_s, "android-tensor") == 0 || strcmp(gpu_s, "tensor") == 0 || strcmp(gpu_s, "pixel") == 0) return CF_GPU_ANDROID_TENSOR;
    if (strcmp(gpu_s, "android-rockchip") == 0 || strcmp(gpu_s, "rockchip") == 0 || strcmp(gpu_s, "allwinner") == 0 || strcmp(gpu_s, "amlogic") == 0) return CF_GPU_ANDROID_ROCKCHIP;
    if (strcmp(gpu_s, "android-mediacodec") == 0 || strcmp(gpu_s, "android") == 0 || strcmp(gpu_s, "mediacodec") == 0) return CF_GPU_ANDROID_MEDIACODEC;
    if (strcmp(gpu_s, "cpu") == 0) return CF_GPU_CPU;
    return CF_GPU_AUTO;
}

static cf_codec_t parse_codec_name(const char *codec_s) {
    if (!codec_s || !codec_s[0]) return CF_CODEC_HEVC10;
    if (strcmp(codec_s, "prores10") == 0) return CF_CODEC_PRORES10;
    if (strcmp(codec_s, "av1") == 0) return CF_CODEC_AV1_10;
    if (strcmp(codec_s, "h264") == 0) return CF_CODEC_H264;
    return CF_CODEC_HEVC10;
}

static cf_hdr_mode_t parse_hdr_name(const char *hdr_s) {
    if (!hdr_s || !hdr_s[0]) return CF_HDR_PQ;
    if (strcmp(hdr_s, "hlg") == 0) return CF_HDR_HLG;
    if (strcmp(hdr_s, "sdr") == 0) return CF_HDR_SDR;
    return CF_HDR_PQ;
}

static void stream_close_session(cf_stream_session_t *s, int *out_rc) {
    int rc = -1;
    if (s->pipe) {
        rc = pclose(s->pipe);
        s->pipe = NULL;
    }
    if (out_rc) *out_rc = rc;
    (void)unlink(CF_STREAM_AUDIO_WAV);
    s->has_audio = false;
}

/* Opens a native Linux folder, save-file, or open-file dialog (zenity / kdialog / yad). */
static void handle_pick_path(const char *body, char *resp, size_t resp_sz) {
    char mode[32] = "folder";
    char default_name[256] = "cineforja_export.mp4";
    char start_dir[512] = "";
    char title[192] = "";
    json_get_str(body, "mode", mode, sizeof(mode));
    json_get_str(body, "defaultName", default_name, sizeof(default_name));
    json_get_str(body, "startDir", start_dir, sizeof(start_dir));
    json_get_str(body, "title", title, sizeof(title));

    if (!is_safe_path(default_name)) snprintf(default_name, sizeof(default_name), "cineforja_export.mp4");
    if (!is_safe_path(start_dir)) start_dir[0] = '\0';
    if (!is_safe_path(title)) title[0] = '\0';
    if (!start_dir[0]) {
        const char *home = getenv("HOME");
        if (home && is_safe_path(home)) snprintf(start_dir, sizeof(start_dir), "%s", home);
    }

    char suggested[768];
    if (start_dir[0]) snprintf(suggested, sizeof(suggested), "%s/%s", start_dir, default_name);
    else snprintf(suggested, sizeof(suggested), "%s", default_name);

    bool use_zenity = has_cmd("zenity");
    bool use_kdialog = !use_zenity && has_cmd("kdialog");
    bool use_yad = !use_zenity && !use_kdialog && has_cmd("yad");

    if (!use_zenity && !use_kdialog && !use_yad) {
        snprintf(resp, resp_sz,
                 "{\"ok\":false,\"unavailable\":true,"
                 "\"error\":\"No se encontro zenity, kdialog ni yad. Instala con: sudo apt install zenity\"}");
        return;
    }

    char cmd[1536];
    bool is_save = (strcmp(mode, "save") == 0);
    bool is_open = (strcmp(mode, "open") == 0);
    const char *dlg_title = title[0] ? title
        : is_save ? "ZeroCut — Guardar video exportado"
        : is_open ? "ZeroCut — Elegir archivo"
        : "ZeroCut — Elegir carpeta de guardado";

    if (use_zenity) {
        if (is_save) {
            snprintf(cmd, sizeof(cmd),
                     "zenity --file-selection --save --confirm-overwrite "
                     "--title='%s' --filename='%s' 2>/dev/null", dlg_title, suggested);
        } else if (is_open) {
            snprintf(cmd, sizeof(cmd),
                     "zenity --file-selection "
                     "--title='%s' --filename='%s/' 2>/dev/null", dlg_title, start_dir[0] ? start_dir : ".");
        } else {
            snprintf(cmd, sizeof(cmd),
                     "zenity --file-selection --directory "
                     "--title='%s' --filename='%s/' 2>/dev/null", dlg_title, start_dir[0] ? start_dir : ".");
        }
    } else if (use_kdialog) {
        if (is_save) {
            snprintf(cmd, sizeof(cmd),
                     "kdialog --getsavefilename '%s' --title '%s' 2>/dev/null", suggested, dlg_title);
        } else if (is_open) {
            snprintf(cmd, sizeof(cmd),
                     "kdialog --getopenfilename '%s' --title '%s' 2>/dev/null",
                     start_dir[0] ? start_dir : ".", dlg_title);
        } else {
            snprintf(cmd, sizeof(cmd),
                     "kdialog --getexistingdirectory '%s' --title '%s' 2>/dev/null",
                     start_dir[0] ? start_dir : ".", dlg_title);
        }
    } else {
        if (is_save) {
            snprintf(cmd, sizeof(cmd),
                     "yad --file --save --confirm-overwrite "
                     "--title='%s' --filename='%s' 2>/dev/null", dlg_title, suggested);
        } else if (is_open) {
            snprintf(cmd, sizeof(cmd),
                     "yad --file --title='%s' --filename='%s/' 2>/dev/null",
                     dlg_title, start_dir[0] ? start_dir : ".");
        } else {
            snprintf(cmd, sizeof(cmd),
                     "yad --file --directory --title='%s' --filename='%s/' 2>/dev/null",
                     dlg_title, start_dir[0] ? start_dir : ".");
        }
    }

    FILE *fp = popen(cmd, "r");
    if (!fp) {
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"No se pudo abrir el dialogo del sistema\"}");
        return;
    }

    char picked[1024] = "";
    if (!fgets(picked, sizeof(picked), fp)) picked[0] = '\0';
    int status = pclose(fp);

    size_t len = strlen(picked);
    while (len > 0 && (picked[len - 1] == '\n' || picked[len - 1] == '\r')) picked[--len] = '\0';

    if (status != 0 || len == 0) {
        snprintf(resp, resp_sz, "{\"ok\":false,\"cancelled\":true}");
        return;
    }

    char esc[2048];
    json_escape_str(picked, esc, sizeof(esc));
    snprintf(resp, resp_sz, "{\"ok\":true,\"mode\":\"%s\",\"path\":\"%s\"}",
             is_save ? "save" : (is_open ? "open" : "folder"), esc);
}

static void handle_whisper_check(const char *body, char *resp, size_t resp_sz) {
    char engine[64] = "whisper-cpp";
    char bin[512] = "";
    char model[512] = "";
    json_get_str(body, "engine", engine, sizeof(engine));
    json_get_str(body, "bin", bin, sizeof(bin));
    json_get_str(body, "model", model, sizeof(model));

    if (strcmp(engine, "energy") == 0) {
        snprintf(resp, resp_sz,
                 "{\"ok\":true,\"engine\":\"energy\",\"binaryOk\":true,\"modelOk\":true,"
                 "\"message\":\"Modo energia de voz activo (sin modelo Whisper).\"}");
        return;
    }

    bool binary_ok = false;
    bool model_ok = false;
    char msg[512] = "";

    if (strcmp(engine, "whisper-cpp") == 0) {
        const char *exe = bin[0] ? bin : (has_cmd("whisper-cli") ? "whisper-cli" : "main");
        binary_ok = check_executable_path(exe);
        model_ok = (model[0] && is_safe_path(model) && access(model, R_OK) == 0);
        if (binary_ok && model_ok) {
            snprintf(msg, sizeof(msg), "Listo: whisper.cpp (%s) + modelo accesible.", exe);
        } else if (!binary_ok && !model_ok) {
            snprintf(msg, sizeof(msg), "Falta el ejecutable whisper.cpp (%s) y el modelo .bin.", exe);
        } else if (!binary_ok) {
            snprintf(msg, sizeof(msg), "No se encontro ejecutable whisper.cpp (%s).", exe);
        } else {
            snprintf(msg, sizeof(msg), "No se puede leer el archivo de modelo .bin.");
        }
    } else {
        const char *py = bin[0] ? bin : (has_cmd("python3") ? "python3" : "python");
        binary_ok = check_executable_path(py);
        const char *mod = (strcmp(engine, "faster-whisper") == 0) ? "faster_whisper" : "whisper";
        bool pkg_ok = false;
        if (binary_ok && is_safe_path(py)) {
            char tcmd[768];
            snprintf(tcmd, sizeof(tcmd), "'%s' -c \"import %s\" >/dev/null 2>&1", py, mod);
            pkg_ok = (system(tcmd) == 0);
        }
        bool is_path = (strchr(model, '/') != NULL);
        model_ok = model[0] ? (!is_path || (is_safe_path(model) && access(model, R_OK) == 0)) : true;
        if (binary_ok && pkg_ok && model_ok) {
            snprintf(msg, sizeof(msg), "Listo: %s con %s y modelo '%s'.", py, mod, model[0] ? model : "base");
        } else if (!binary_ok) {
            snprintf(msg, sizeof(msg), "No se encontro interprete Python (%s).", py);
        } else if (!pkg_ok) {
            snprintf(msg, sizeof(msg), "Falta el modulo Python '%s' en %s.", mod, py);
        } else {
            snprintf(msg, sizeof(msg), "No se puede leer la ruta de modelo especificada.");
        }
        binary_ok = binary_ok && pkg_ok;
    }

    char esc[1024];
    json_escape_str(msg, esc, sizeof(esc));
    snprintf(resp, resp_sz,
             "{\"ok\":%s,\"engine\":\"%s\",\"binaryOk\":%s,\"modelOk\":%s,\"message\":\"%s\"}",
             (binary_ok && model_ok) ? "true" : "false", engine,
             binary_ok ? "true" : "false", model_ok ? "true" : "false", esc);
}

static void handle_whisper_transcribe(const char *query, const char *raw_audio, size_t audio_len,
                                      char *resp, size_t resp_sz) {
    char engine[64] = "whisper-cpp";
    char bin[512] = "";
    char model[512] = "";
    char lang[32] = "auto";
    char thr_s[16] = "4";
    char words_s[8] = "0";

    query_get_param(query, "engine", engine, sizeof(engine));
    query_get_param(query, "bin", bin, sizeof(bin));
    query_get_param(query, "model", model, sizeof(model));
    query_get_param(query, "lang", lang, sizeof(lang));
    query_get_param(query, "threads", thr_s, sizeof(thr_s));
    query_get_param(query, "words", words_s, sizeof(words_s));

    int threads = atoi(thr_s);
    if (threads < 1 || threads > 64) threads = 4;
    bool want_words = (strcmp(words_s, "1") == 0 || strcmp(words_s, "true") == 0);
    if (!is_safe_lang(lang)) snprintf(lang, sizeof(lang), "auto");

    if (!raw_audio || audio_len < 64) {
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"Audio vacio para transcribir\"}");
        return;
    }
    if ((bin[0] && !is_safe_path(bin)) || (model[0] && !is_safe_path(model))) {
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"Ruta de Whisper o modelo invalida\"}");
        return;
    }

    FILE *fp = fopen(CF_WHISPER_RAW, "wb");
    if (!fp) {
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"No se pudo escribir audio temporal\"}");
        return;
    }
    fwrite(raw_audio, 1, audio_len, fp);
    fclose(fp);

    /* Convert any input format to 16 kHz mono WAV expected by Whisper */
    char conv[512];
    snprintf(conv, sizeof(conv),
             "ffmpeg -y -hide_banner -loglevel error -i '%s' -ar 16000 -ac 1 -c:a pcm_s16le '%s'",
             CF_WHISPER_RAW, CF_WHISPER_WAV);
    if (system(conv) != 0) {
        (void)unlink(CF_WHISPER_RAW);
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"ffmpeg no pudo convertir el audio a WAV 16kHz\"}");
        return;
    }
    (void)unlink(CF_WHISPER_RAW);

    if (strcmp(engine, "whisper-cpp") == 0) {
        const char *exe = bin[0] ? bin : (has_cmd("whisper-cli") ? "whisper-cli" : "main");
        if (!check_executable_path(exe) || !model[0] || access(model, R_OK) != 0) {
            (void)unlink(CF_WHISPER_WAV);
            snprintf(resp, resp_sz,
                     "{\"ok\":false,\"error\":\"Configura el binario whisper.cpp y la ruta del modelo .bin en Ajustes\"}");
            return;
        }
        char out_srt[256];
        snprintf(out_srt, sizeof(out_srt), "%s.srt", CF_WHISPER_OUT);
        (void)unlink(out_srt);

        char cmd[2048];
        snprintf(cmd, sizeof(cmd),
                 "'%s' -m '%s' -f '%s' -l '%s' -t %d -osrt -of '%s' >/dev/null 2>&1",
                 exe, model, CF_WHISPER_WAV, lang, threads, CF_WHISPER_OUT);
        int rc = system(cmd);
        (void)unlink(CF_WHISPER_WAV);
        if (rc != 0 || access(out_srt, R_OK) != 0) {
            snprintf(resp, resp_sz,
                     "{\"ok\":false,\"error\":\"whisper.cpp fallo al transcribir. Verifica la ruta del modelo y ejecutable.\"}");
            return;
        }
        size_t slen = 0;
        char *srt = read_file_all(out_srt, &slen);
        (void)unlink(out_srt);
        if (!srt) {
            snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"Salida SRT vacia\"}");
            return;
        }
        size_t esc_cap = slen * 2 + 16;
        if (esc_cap > resp_sz - 128) esc_cap = resp_sz - 128;
        char *esc = malloc(esc_cap);
        if (!esc) { free(srt); snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"Memoria insuficiente\"}"); return; }
        json_escape_str(srt, esc, esc_cap);
        free(srt);
        snprintf(resp, resp_sz, "{\"ok\":true,\"engine\":\"whisper-cpp\",\"format\":\"srt\",\"srt\":\"%s\"}", esc);
        free(esc);
        return;
    }

    /* Python faster-whisper or openai-whisper */
    const char *py = bin[0] ? bin : (has_cmd("python3") ? "python3" : "python");
    if (!check_executable_path(py)) {
        (void)unlink(CF_WHISPER_WAV);
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"No se encontro Python en Ajustes\"}");
        return;
    }

    const char *model_arg = model[0] ? model : "base";
    char script[2048];
    if (strcmp(engine, "faster-whisper") == 0) {
        snprintf(script, sizeof(script),
                 "import json,sys;from faster_whisper import WhisperModel;"
                 "m=WhisperModel('%s',device='cpu',compute_type='int8',cpu_threads=%d);"
                 "lg=None if '%s'=='auto' else '%s';"
                 "segs,info=m.transcribe('%s',language=lg,word_timestamps=%s);"
                 "out=[{'start':round(s.start,3),'end':round(s.end,3),'text':s.text.strip(),"
                 "'words':[{'start':round(w.start,3),'end':round(w.end,3),'word':w.word.strip()} for w in (s.words or [])]} for s in segs];"
                 "print(json.dumps({'ok':True,'engine':'faster-whisper','format':'json','language':info.language,'cues':out},ensure_ascii=False))",
                 model_arg, threads, lang, lang, CF_WHISPER_WAV, want_words ? "True" : "False");
    } else {
        snprintf(script, sizeof(script),
                 "import json,whisper;"
                 "m=whisper.load_model('%s');"
                 "lg=None if '%s'=='auto' else '%s';"
                 "r=m.transcribe('%s',language=lg,word_timestamps=%s);"
                 "out=[{'start':round(s['start'],3),'end':round(s['end'],3),'text':s['text'].strip(),"
                 "'words':[{'start':round(w['start'],3),'end':round(w['end'],3),'word':w['word'].strip()} for w in s.get('words',[])]} for s in r.get('segments',[])];"
                 "print(json.dumps({'ok':True,'engine':'python-whisper','format':'json','language':r.get('language',''),'cues':out},ensure_ascii=False))",
                 model_arg, lang, lang, CF_WHISPER_WAV, want_words ? "True" : "False");
    }

    char cmd[3072];
    snprintf(cmd, sizeof(cmd), "'%s' -c \"%s\" 2>/dev/null", py, script);
    FILE *pf = popen(cmd, "r");
    if (!pf) {
        (void)unlink(CF_WHISPER_WAV);
        snprintf(resp, resp_sz, "{\"ok\":false,\"error\":\"No se pudo iniciar Python Whisper\"}");
        return;
    }
    size_t got = 0;
    while (got + 1 < resp_sz) {
        size_t n = fread(resp + got, 1, resp_sz - 1 - got, pf);
        if (n == 0) break;
        got += n;
    }
    resp[got] = '\0';
    int rc = pclose(pf);
    (void)unlink(CF_WHISPER_WAV);

    /* Find the JSON object line in case Python printed warnings */
    char *jstart = strstr(resp, "{\"ok\"");
    if (rc != 0 || !jstart) {
        snprintf(resp, resp_sz,
                 "{\"ok\":false,\"error\":\"Error ejecutando Whisper en Python. Revisa la ruta del interprete, modelo e instalacion.\"}");
        return;
    }
    if (jstart != resp) memmove(resp, jstart, strlen(jstart) + 1);
}

/* Dynamically reads full HTTP/1.1 request including binary payloads up to 32 MB */
static char *read_http_request_dyn(int fd, size_t *out_total, size_t *out_header_end) {
    size_t cap = 65536;
    size_t total = 0;
    size_t header_end = 0;
    long content_len = -1;
    char *buf = malloc(cap);
    if (!buf) return NULL;

    for (;;) {
        if (total + 1 >= cap) {
            if (cap >= CF_MAX_HTTP_BODY) break;
            size_t new_cap = cap * 2;
            if (new_cap > CF_MAX_HTTP_BODY) new_cap = CF_MAX_HTTP_BODY;
            char *nb = realloc(buf, new_cap);
            if (!nb) break;
            buf = nb;
            cap = new_cap;
        }
        ssize_t n = read(fd, buf + total, cap - 1 - total);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        total += (size_t)n;
        buf[total] = '\0';

        if (!header_end) {
            char *hdr = strstr(buf, "\r\n\r\n");
            if (hdr) {
                header_end = (size_t)(hdr - buf) + 4;
                char *cl = strstr(buf, "Content-Length:");
                if (!cl) cl = strstr(buf, "content-length:");
                if (cl && cl < hdr) {
                    content_len = strtol(cl + 15, NULL, 10);
                    if (content_len > 0 && header_end + (size_t)content_len + 1 > cap &&
                        header_end + (size_t)content_len + 1 <= CF_MAX_HTTP_BODY) {
                        size_t need = header_end + (size_t)content_len + 1;
                        char *nb = realloc(buf, need);
                        if (nb) { buf = nb; cap = need; }
                    }
                }
            }
        }
        if (header_end) {
            if (content_len < 0) break;
            if (total >= header_end + (size_t)content_len) break;
        }
    }
    *out_total = total;
    *out_header_end = header_end;
    return buf;
}

static char *read_editor_html_fallback(const char *html_path, size_t *out_len) {
    const char *candidates[] = { html_path, "editor.html", "native/editor.html", "../index.html", NULL };
    for (int i = 0; candidates[i]; i++) {
        if (!candidates[i][0]) continue;
        char *buf = read_file_all(candidates[i], out_len);
        if (buf) return buf;
    }
    return NULL;
}

static char *read_guide_txt(const char *html_path, size_t *out_len) {
    char same_dir[512] = "";
    if (html_path && html_path[0]) {
        snprintf(same_dir, sizeof(same_dir), "%s", html_path);
        char *sl = strrchr(same_dir, '/');
        if (sl) { *(sl + 1) = '\0'; strncat(same_dir, "Como funciona.txt", sizeof(same_dir) - strlen(same_dir) - 1); }
        else snprintf(same_dir, sizeof(same_dir), "Como funciona.txt");
    }
    const char *candidates[] = { same_dir, "Como funciona.txt", "native/Como funciona.txt", "../Como funciona.txt", NULL };
    for (int i = 0; candidates[i]; i++) {
        if (!candidates[i][0]) continue;
        char *buf = read_file_all(candidates[i], out_len);
        if (buf) return buf;
    }
    return NULL;
}

int cf_http_serve(cf_project_t *proj, const char *html_path, int port) {
    (void)signal(SIGPIPE, SIG_IGN);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0) { perror("socket"); return -1; }
    int opt = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);

    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) { perror("bind"); close(srv); return -1; }
    if (listen(srv, 16) < 0) { perror("listen"); close(srv); return -1; }

    printf("CineForja C11 nativo activo en: http://127.0.0.1:%d/\n", port);
    printf("UI HTML sin dependencias: %s\n", html_path);
    printf("API: /api/state | /api/hardware | /api/neural/check | /api/command | /api/pick-path | /api/export/{begin,audio,frame,finish,cancel} | /api/whisper/{check,transcribe}\n");
    fflush(stdout);

    char *resp = calloc(1, 262144);
    if (!resp) { close(srv); return -1; }
    cf_stream_session_t stream_sess;
    memset(&stream_sess, 0, sizeof(stream_sess));

    for (;;) {
        int cli = accept(srv, NULL, NULL);
        if (cli < 0) continue;

        size_t total = 0, header_end = 0;
        char *req = read_http_request_dyn(cli, &total, &header_end);
        if (!req || total == 0) { free(req); close(cli); continue; }

        char method[16] = {0}, full_path[1024] = {0};
        sscanf(req, "%15s %1023s", method, full_path);
        char *qmark = strchr(full_path, '?');
        const char *query = "";
        if (qmark) { *qmark = '\0'; query = qmark + 1; }
        char decoded_path[1024] = {0};
        url_decode(full_path, decoded_path, sizeof(decoded_path));
        /* Collapse double slashes and strip trailing slash (except root) */
        const char *path = decoded_path;
        while (path[0] == '/' && path[1] == '/') path++;
        size_t plen = strlen(decoded_path);
        if (plen > 1 && decoded_path[plen - 1] == '/') decoded_path[plen - 1] = '\0';

        const char *body = header_end ? (req + header_end) : "";
        size_t body_len = header_end && total >= header_end ? (total - header_end) : 0;
        bool is_head = (strcmp(method, "HEAD") == 0);
        bool is_get_or_head = (strcmp(method, "GET") == 0 || is_head);

        if (strcmp(method, "OPTIONS") == 0) {
            send_http_response(cli, "204 No Content", "text/plain", "", 0, true);
        } else if (is_get_or_head && strcmp(path, "/favicon.ico") == 0) {
            send_http_response(cli, "204 No Content", "image/x-icon", "", 0, true);
        } else if (is_get_or_head && (strcmp(path, "/Como funciona.txt") == 0 || strcmp(path, "/como-funciona.txt") == 0)) {
            size_t glen = 0;
            char *guide = read_guide_txt(html_path, &glen);
            if (guide) {
                send_http_response(cli, "200 OK", "text/plain; charset=utf-8", guide, glen, is_head);
                free(guide);
            } else {
                const char *msg = "No se encontro Como funciona.txt";
                send_http_response(cli, "404 Not Found", "text/plain; charset=utf-8", msg, strlen(msg), is_head);
            }
        } else if (is_get_or_head && strncmp(path, "/api/", 5) != 0) {
            size_t hlen = 0;
            char *html = read_editor_html_fallback(html_path, &hlen);
            if (html) {
                send_http_response(cli, "200 OK", "text/html; charset=utf-8", html, hlen, is_head);
                free(html);
            } else {
                const char *msg = "<h1>No se encontro editor.html</h1>";
                send_http_response(cli, "404 Not Found", "text/html; charset=utf-8", msg, strlen(msg), is_head);
            }
        } else if (strcmp(path, "/api/state") == 0) {
            size_t len = cf_project_to_json(proj, resp, 262144);
            send_http_response(cli, "200 OK", "application/json", resp, len, is_head);
        } else if (strcmp(path, "/api/hardware") == 0) {
            cf_hw_info_t hw;
            cf_probe_hardware(&hw);
            cf_hw_to_json(&hw, resp, 4096);
            send_http_response(cli, "200 OK", "application/json", resp, strlen(resp), is_head);
        } else if (strcmp(path, "/api/neural/check") == 0 && strcmp(method, "POST") == 0) {
            cf_hw_info_t hw;
            cf_probe_hardware(&hw);
            char feat[64] = "upscale";
            json_get_str(body, "feature", feat, sizeof(feat));
            if (hw.neural_allowed) {
                snprintf(resp, 1024,
                         "{\"ok\":true,\"locked\":false,\"feature\":\"%s\",\"tier\":\"%s\",\"reason\":\"%s\"}",
                         feat, hw.tier, hw.reason);
                send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
            } else {
                snprintf(resp, 1024,
                         "{\"ok\":false,\"locked\":true,\"feature\":\"%s\",\"reason\":\"%s\"}",
                         feat, hw.reason);
                send_http_response_full(cli, "403 Forbidden", "application/json", resp, strlen(resp));
            }
        } else if (strcmp(path, "/api/command") == 0 && strcmp(method, "POST") == 0) {
            cf_project_apply_command(proj, body, resp, 4096);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/pick-path") == 0 && strcmp(method, "POST") == 0) {
            handle_pick_path(body, resp, 4096);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/whisper/check") == 0 && strcmp(method, "POST") == 0) {
            handle_whisper_check(body, resp, 4096);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/whisper/transcribe") == 0 && strcmp(method, "POST") == 0) {
            handle_whisper_transcribe(query, body, body_len, resp, 262144);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export/audio") == 0 && strcmp(method, "POST") == 0) {
            FILE *af = fopen(CF_STREAM_AUDIO_WAV, "wb");
            if (!af || body_len == 0) {
                if (af) fclose(af);
                snprintf(resp, 512, "{\"ok\":false,\"error\":\"No se pudo guardar audio de exportacion\"}");
            } else {
                fwrite(body, 1, body_len, af);
                fclose(af);
                stream_sess.has_audio = true;
                snprintf(resp, 512, "{\"ok\":true,\"bytes\":%zu}", body_len);
            }
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export/begin") == 0 && strcmp(method, "POST") == 0) {
            if (stream_sess.pipe) stream_close_session(&stream_sess, NULL);
            cf_export_opts_t opts;
            cf_export_opts_default(proj, &opts);

            char out_path[512] = "", out_dir[384] = "", file_name[128] = "";
            char codec_s[32] = "", hdr_s[16] = "", gpu_s[32] = "", dev_s[256] = "", img_codec[16] = "mjpeg";
            json_get_str(body, "outputPath", out_path, sizeof(out_path));
            json_get_str(body, "outputDir", out_dir, sizeof(out_dir));
            json_get_str(body, "fileName", file_name, sizeof(file_name));
            json_get_str(body, "codec", codec_s, sizeof(codec_s));
            json_get_str(body, "hdr", hdr_s, sizeof(hdr_s));
            json_get_str(body, "gpu", gpu_s, sizeof(gpu_s));
            json_get_str(body, "device", dev_s, sizeof(dev_s));
            json_get_str(body, "imgCodec", img_codec, sizeof(img_codec));
            int smooth_slow = json_get_int(body, "smoothSlowMo", 0);
            bool has_audio = json_get_bool(body, "hasAudio", false);

            if (out_path[0]) snprintf(opts.output_path, sizeof(opts.output_path), "%s", out_path);
            else if (out_dir[0] && file_name[0]) {
                size_t dl = strlen(out_dir);
                if (dl > 1 && out_dir[dl - 1] == '/') out_dir[dl - 1] = '\0';
                snprintf(opts.output_path, sizeof(opts.output_path), "%s/%s", out_dir, file_name);
            } else if (file_name[0]) snprintf(opts.output_path, sizeof(opts.output_path), "%s", file_name);
            else snprintf(opts.output_path, sizeof(opts.output_path), "cineforja_export_4k_hdr.mp4");

            if (!is_safe_path(opts.output_path)) {
                snprintf(resp, 512, "{\"ok\":false,\"error\":\"Ruta de salida no valida\"}");
                send_http_response_full(cli, "400 Bad Request", "application/json", resp, strlen(resp));
                free(req); close(cli); continue;
            }
            opts.codec = parse_codec_name(codec_s);
            opts.hdr_mode = parse_hdr_name(hdr_s);
            opts.gpu_backend = parse_gpu_name(gpu_s);
            if (dev_s[0] && is_safe_path(dev_s)) snprintf(opts.dri_device, sizeof(opts.dri_device), "%s", dev_s);

            int req_w = json_get_int(body, "width", opts.width);
            int req_h = json_get_int(body, "height", opts.height);
            int req_fps = json_get_int(body, "fps", opts.fps);
            if (req_w >= 160 && req_w <= 7680) opts.width = (req_w / 2) * 2;
            if (req_h >= 120 && req_h <= 4320) opts.height = (req_h / 2) * 2;
            if (req_fps >= 10 && req_fps <= 120) opts.fps = req_fps;

            ensure_parent_dir(opts.output_path);
            char cmd[3072];
            char backend_used[32] = "cpu";
            const char *audio_file = (has_audio && access(CF_STREAM_AUDIO_WAV, R_OK) == 0) ? CF_STREAM_AUDIO_WAV : NULL;
            cf_build_ffmpeg_stream_cmd(&opts, img_codec, audio_file, smooth_slow,
                                       cmd, sizeof(cmd), backend_used, sizeof(backend_used));
            printf("[EXPORT 1:1] Backend=%s | %dx%d @ %dfps | %s\n", backend_used, opts.width, opts.height, opts.fps, opts.output_path);
            fflush(stdout);

            stream_sess.pipe = popen(cmd, "w");
            if (!stream_sess.pipe) {
                snprintf(resp, 512, "{\"ok\":false,\"error\":\"No se pudo iniciar ffmpeg\"}");
            } else {
                snprintf(stream_sess.output_path, sizeof(stream_sess.output_path), "%s", opts.output_path);
                snprintf(stream_sess.backend, sizeof(stream_sess.backend), "%s", backend_used);
                stream_sess.width = opts.width;
                stream_sess.height = opts.height;
                stream_sess.fps = opts.fps;
                stream_sess.frames = 0;
                char esc_out[1024];
                json_escape_str(opts.output_path, esc_out, sizeof(esc_out));
                snprintf(resp, 2048,
                         "{\"ok\":true,\"backend\":\"%s\",\"output\":\"%s\",\"width\":%d,\"height\":%d,\"fps\":%d}",
                         backend_used, esc_out, opts.width, opts.height, opts.fps);
            }
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export/frame") == 0 && strcmp(method, "POST") == 0) {
            if (!stream_sess.pipe || body_len == 0) {
                snprintf(resp, 512, "{\"ok\":false,\"error\":\"No hay sesion de exportacion activa\"}");
            } else {
                size_t wrote = fwrite(body, 1, body_len, stream_sess.pipe);
                if (wrote == body_len) {
                    stream_sess.frames++;
                    snprintf(resp, 256, "{\"ok\":true,\"frames\":%d}", stream_sess.frames);
                } else {
                    snprintf(resp, 512, "{\"ok\":false,\"error\":\"Error escribiendo fotograma en ffmpeg\"}");
                }
            }
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export/finish") == 0 && strcmp(method, "POST") == 0) {
            int frames = stream_sess.frames;
            char out_copy[CF_MAX_PATH];
            snprintf(out_copy, sizeof(out_copy), "%s", stream_sess.output_path);
            char bcopy[32];
            snprintf(bcopy, sizeof(bcopy), "%s", stream_sess.backend);
            int w = stream_sess.width, h = stream_sess.height, fps = stream_sess.fps;
            int rc = -1;
            stream_close_session(&stream_sess, &rc);
            char esc_out[1024];
            json_escape_str(out_copy, esc_out, sizeof(esc_out));
            snprintf(resp, 2048,
                     "{\"ok\":%s,\"output\":\"%s\",\"backend\":\"%s\",\"frames\":%d,\"width\":%d,\"height\":%d,\"fps\":%d}",
                     rc == 0 ? "true" : "false", esc_out, bcopy, frames, w, h, fps);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export/cancel") == 0 && strcmp(method, "POST") == 0) {
            stream_close_session(&stream_sess, NULL);
            snprintf(resp, 256, "{\"ok\":true,\"cancelled\":true}");
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else if (strcmp(path, "/api/export") == 0 && strcmp(method, "POST") == 0) {
            cf_export_opts_t opts;
            cf_export_opts_default(proj, &opts);
            char out_path[512] = "", out_dir[384] = "", file_name[128] = "";
            char codec_s[32] = "", hdr_s[16] = "", gpu_s[32] = "", dev_s[256] = "";
            json_get_str(body, "outputPath", out_path, sizeof(out_path));
            json_get_str(body, "outputDir", out_dir, sizeof(out_dir));
            json_get_str(body, "fileName", file_name, sizeof(file_name));
            json_get_str(body, "codec", codec_s, sizeof(codec_s));
            json_get_str(body, "hdr", hdr_s, sizeof(hdr_s));
            json_get_str(body, "gpu", gpu_s, sizeof(gpu_s));
            json_get_str(body, "device", dev_s, sizeof(dev_s));

            if (out_path[0]) snprintf(opts.output_path, sizeof(opts.output_path), "%s", out_path);
            else if (out_dir[0] && file_name[0]) {
                size_t dl = strlen(out_dir);
                if (dl > 1 && out_dir[dl - 1] == '/') out_dir[dl - 1] = '\0';
                snprintf(opts.output_path, sizeof(opts.output_path), "%s/%s", out_dir, file_name);
            } else if (file_name[0]) snprintf(opts.output_path, sizeof(opts.output_path), "%s", file_name);
            else snprintf(opts.output_path, sizeof(opts.output_path), "cineforja_export_4k_hdr.mp4");

            if (!is_safe_path(opts.output_path)) {
                snprintf(resp, 512, "{\"ok\":false,\"error\":\"Ruta de salida no valida\"}");
                send_http_response_full(cli, "400 Bad Request", "application/json", resp, strlen(resp));
                free(req); close(cli); continue;
            }
            if (codec_s[0]) opts.codec = parse_codec_name(codec_s);
            if (hdr_s[0]) opts.hdr_mode = parse_hdr_name(hdr_s);
            if (gpu_s[0]) opts.gpu_backend = parse_gpu_name(gpu_s);
            if (dev_s[0] && is_safe_path(dev_s)) snprintf(opts.dri_device, sizeof(opts.dri_device), "%s", dev_s);

            int req_w = json_get_int(body, "exportWidth", json_get_int(body, "width", opts.width));
            int req_h = json_get_int(body, "exportHeight", json_get_int(body, "height", opts.height));
            int req_fps = json_get_int(body, "exportFps", json_get_int(body, "fps", opts.fps));
            double req_dur = json_get_double(body, "duration", proj->duration);
            if (req_w >= 160 && req_w <= 7680) opts.width = (req_w / 2) * 2;
            if (req_h >= 120 && req_h <= 4320) opts.height = (req_h / 2) * 2;
            if (req_fps >= 10 && req_fps <= 120) opts.fps = req_fps;
            if (req_dur >= 0.5 && req_dur <= 3600.0) proj->duration = req_dur;

            ensure_parent_dir(opts.output_path);
            int rc = cf_export_video(proj, &opts, NULL, NULL);
            char esc_out[1024];
            json_escape_str(opts.output_path, esc_out, sizeof(esc_out));
            snprintf(resp, 2048,
                     "{\"ok\":%s,\"output\":\"%s\",\"width\":%d,\"height\":%d,\"fps\":%d}",
                     rc == 0 ? "true" : "false", esc_out, opts.width, opts.height, opts.fps);
            send_http_response_full(cli, "200 OK", "application/json", resp, strlen(resp));
        } else {
            char esc_path[1024];
            json_escape_str(path, esc_path, sizeof(esc_path));
            printf("[HTTP 404] %s %s\n", method, path);
            fflush(stdout);
            snprintf(resp, 1280, "{\"ok\":false,\"error\":\"Ruta no encontrada\",\"path\":\"%s\"}", esc_path);
            send_http_response_full(cli, "404 Not Found", "application/json", resp, strlen(resp));
        }
        free(req);
        close(cli);
    }

    stream_close_session(&stream_sess, NULL);
    free(resp);
    close(srv);
    return 0;
}
