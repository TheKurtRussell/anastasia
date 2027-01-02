/*
 * Records MP4: H.264 from the P4's encoder, sound from the two microphones.
 *
 *   camera thread -> (rotated picture) -> encoder thread \
 *   microphones   -> sound thread (AAC) ----------------- > packets -> writer thread -> card
 *
 * The packet store in PSRAM holds ten seconds or more, so a slow moment of the
 * card costs nothing. If the card can't keep up for longer, quality steps down
 * first; only then are pictures dropped, up to the next complete one.
 */
#include <Arduino.h>
#include <M5Unified.h>
#include <atomic>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "anastasia_ui.h"
#include "crash.h"
#include "mp4.h"
#include "photos.h"
#include "files.h"
#include "music.h"
#include "record.h"
#include "esp_heap_caps.h"
#include "esp_h264_enc_param.h"
#include "esp_h264_enc_single.h"
#include "esp_h264_enc_single_hw.h"
extern "C" {
#include "voAAC.h"
#include "cmnMemory.h"
}

static constexpr uint32_t STORE = 6 * 1024 * 1024, RATE = 48000;
static const uint32_t STEPS[] = { 4000000, 3000000, 2000000, 1200000 };

static std::atomic<int>  s_phase{VIDEO_IDLE}, s_rot{3}, s_step{0};
static std::atomic<bool> s_run{false}, s_stop{false}, s_poster{false}, s_enc_done{true}, s_mic_done{true}, s_lent{false}, s_need_key{false}, s_cam{false};
static std::atomic<int64_t> s_t0{0}; static std::atomic<int> s_secs{0};
static std::atomic<const char *> s_err{nullptr};
static SemaphoreHandle_t s_lock; static pktq_t s_q;
static uint8_t *s_yuv[2]; static QueueHandle_t s_free, s_full;
struct Pic { uint8_t *p; uint32_t t; };

static void fail(const char *why) { if (!s_err) s_err = why; s_stop = true; }
static bool put(int kind, bool key, uint32_t t, const void *d, uint32_t n) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    /* Pictures leave some room: a gap in the sound would shift all that follows. */
    const bool ok = (kind != 0 || s_q.used + n < s_q.cap - 300000) && pktq_put(&s_q, kind, key, t, d, n);
    xSemaphoreGive(s_lock);
    return ok;
}

/* ---- camera thread ------------------------------------------------------- */
int  rec_rotation(void) { s_cam = true; if (s_run && !s_stop) return s_rot; s_cam = false; return -1; }
void rec_leave(void) { s_cam = false; }
bool rec_needs_poster(void) { return s_run && !s_poster; }
void rec_poster(const uint8_t *j, size_t n) { put(2, false, 0, j, j ? n : 0); s_t0 = esp_timer_get_time(); s_poster = true; }
uint8_t *rec_take(void) { uint8_t *p = nullptr; return s_poster && xQueueReceive(s_free, &p, 0) == pdTRUE ? p : nullptr; }
void rec_give(uint8_t *p, bool ok) {
    const Pic pic = { p, (uint32_t)((esp_timer_get_time() - s_t0) * 9 / 100) };
    if (ok) xQueueSend(s_full, &pic, 0); else xQueueSend(s_free, &p, 0);
}

/* ---- encoder ------------------------------------------------------------- */
static void encoder_task(void *) {
    const bool side = !(s_rot & 1);
    esp_h264_enc_cfg_hw_t c = {};
    c.pic_type = ESP_H264_RAW_FMT_O_UYY_E_VYY; c.gop = 30; c.fps = 30;
    c.res.width = side ? 720 : 1280; c.res.height = side ? 1280 : 720;
    c.rc.bitrate = STEPS[0]; c.rc.qp_min = 20; c.rc.qp_max = 42;
    esp_h264_enc_handle_t enc = nullptr; esp_h264_enc_param_hw_handle_t par = nullptr;
    uint8_t *out = (uint8_t *)heap_caps_aligned_calloc(128, 1, REC_FRAME, MALLOC_CAP_SPIRAM);
    bool open = false;
    if (!out || esp_h264_enc_hw_new(&c, &enc) != ESP_H264_ERR_OK) fail("The video encoder didn't start");
    else if (!(open = esp_h264_enc_open(enc) == ESP_H264_ERR_OK)) fail("The video encoder didn't open");
    if (open) esp_h264_enc_hw_get_param_hd(enc, &par);
    int step = 0, errors = 0; uint32_t last = 0; bool first = true;
    Pic pic;
    for (;;) {
        const bool got = xQueueReceive(s_full, &pic, pdMS_TO_TICKS(50)) == pdTRUE;
        if (!got) { if (s_stop) break; continue; }
        if (open && !(s_err && s_stop)) {
            esp_h264_enc_in_frame_t in = {}; esp_h264_enc_out_frame_t o = {};
            in.raw_data.buffer = pic.p; in.raw_data.len = REC_FRAME; in.pts = pic.t;
            o.raw_data.buffer = out; o.raw_data.len = REC_FRAME;
            const esp_h264_err_t e = esp_h264_enc_process(enc, &in, &o);
            if (e != ESP_H264_ERR_OK) { ESP_LOGE("video", "encoder: %d", (int)e); if (++errors > 15) fail("The video encoder stopped"); }
            else {
                errors = 0;
                const bool key = o.frame_type == ESP_H264_FRAME_TYPE_IDR;
                if (pic.t <= last && !first) pic.t = last + 1;
                if (!s_need_key || key) {
                    if (put(0, key, pic.t, out, o.length)) { s_need_key = false; last = pic.t; first = false; }
                    else { s_need_key = true; if (par) esp_h264_enc_force_idr(&par->base); }
                }
            }
        }
        xQueueSend(s_free, &pic.p, 0);
        if (s_step != step && par) { step = s_step; esp_h264_enc_set_bitrate(&par->base, STEPS[step]); }
    }
    if (open) esp_h264_enc_close(enc);
    if (enc) esp_h264_enc_del(enc);
    heap_caps_free(out);
    s_enc_done = true; vTaskDelete(NULL);
}

/* ---- sound --------------------------------------------------------------- */
static void mic_task(void *) {
    VO_AUDIO_CODECAPI api; VO_MEM_OPERATOR mem = {}; VO_CODEC_INIT_USERDATA ud = {}; VO_HANDLE h = nullptr; AACENC_PARAM par = {};
    mem.Alloc = cmnMemAlloc; mem.Copy = cmnMemCopy; mem.Free = cmnMemFree; mem.Set = cmnMemSet; mem.Check = cmnMemCheck;
    ud.memflag = VO_IMF_USERMEMOPERATOR; ud.memData = &mem;
    par.sampleRate = RATE; par.bitRate = 64000; par.nChannels = 1; par.adtsUsed = 0;
    voGetAACEncAPI(&api);
    static constexpr int NB = 4;                              /* two queued with the driver, one finished, one spare */
    int16_t *pcm = (int16_t *)heap_caps_malloc(NB * 1024 * 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    uint8_t *out = (uint8_t *)malloc(4096);
    bool ok = pcm && out && api.Init(&h, VO_AUDIO_CodingAAC, &ud) == VO_ERR_NONE && api.SetParam(h, VO_PID_AAC_ENCPARAM, &par) == VO_ERR_NONE;
    while (ok && !s_stop && !s_t0) vTaskDelay(1);             /* sound and pictures start together */
    int n = 0;
    while (ok && !s_stop) {
        if (!M5.Mic.record(pcm + (n % NB) * 1024, 1024, RATE, false)) { ok = false; break; }   /* waits while two are queued */
        if (++n < 3) continue;
        int16_t *done = pcm + ((n - 3) % NB) * 1024;          /* the one before the two still queued */
        VO_CODECBUFFER in = {}, o = {}; VO_AUDIO_OUTPUTINFO info = {};
        in.Buffer = (VO_PBYTE)done; in.Length = 2048; o.Buffer = out; o.Length = 4096;
        api.SetInputData(h, &in);
        if (api.GetOutputData(h, &o, &info) == VO_ERR_NONE && o.Length) put(1, false, 0, out, o.Length);
    }
    if (!ok) ESP_LOGE("video", "no sound: microphones or encoder");      /* the video goes on without */
    if (h) api.Uninit(h);
    while (!s_stop) vTaskDelay(pdMS_TO_TICKS(20));
    for (int i = 0; i < 100 && M5.Mic.isRecording(); i++) vTaskDelay(1);
    heap_caps_free(pcm); free(out);
    s_mic_done = true; vTaskDelete(NULL);
}

/* ---- writer: also sets everything up and clears away ---------------------- */
static void writer_task(void *) {
    crash_step("video: preparing");
    const char *root = anastasia_host_card_mount(); mp4_t *m = nullptr; char tmp[64] = "", name[96] = ""; struct stat st; uint64_t total = 0, room = 0;
    if (!s_lock) s_lock = xSemaphoreCreateMutex();
    s_free = xQueueCreate(2, sizeof(uint8_t *)); s_full = xQueueCreate(2, sizeof(Pic));
    memset(&s_q, 0, sizeof(s_q)); s_q.cap = STORE; s_q.b = (uint8_t *)heap_caps_aligned_alloc(16, STORE, MALLOC_CAP_SPIRAM);
    for (auto &y : s_yuv) { y = (uint8_t *)heap_caps_aligned_calloc(128, 1, REC_FRAME, MALLOC_CAP_SPIRAM); if (y) xQueueSend(s_free, &y, 0); }
    const time_t at = time(NULL);
    if (!root) fail("No microSD card");
    else if (!s_q.b || !s_yuv[0] || !s_yuv[1]) fail("Not enough memory");
    else if (anastasia_host_card_space(&total, &room) && room < 30000000) fail("The microSD card is full");
    else {
        struct tm tm; localtime_r(&at, &tm); char stamp[24]; strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", &tm);
        snprintf(name, sizeof(name), "%s/DCIM", root); if (stat(name, &st)) mkdir(name, 0777);
        snprintf(tmp, sizeof(tmp), "%s/DCIM/.video.tmp", root);
        snprintf(name, sizeof(name), "%s/DCIM/VID_%s.mp4", root, stamp);
        s_enc_done = s_mic_done = false;
        if (xTaskCreatePinnedToCore(encoder_task, "venc", 8 * 1024, NULL, 3, NULL, 1) != pdPASS) { s_enc_done = true; fail("Not enough memory"); }
        if (!s_lent || xTaskCreatePinnedToCore(mic_task, "vmic", 12 * 1024, NULL, 4, NULL, 0) != pdPASS) s_mic_done = true;
        s_run = true; s_phase = VIDEO_ON; crash_step("video: recording");
    }
    uint32_t calm = 0; const int64_t begun = esp_timer_get_time();
    while (s_run) {
        xSemaphoreTake(s_lock, portMAX_DELAY); const pkt_t *p = pktq_peek(&s_q); const uint32_t used = s_q.used; xSemaphoreGive(s_lock);
        if (!p) {
            if (s_enc_done && s_mic_done) break;
            if (!s_stop && !m && esp_timer_get_time() - begun > 4000000) fail("No pictures from the camera");
            vTaskDelay(pdMS_TO_TICKS(5)); continue;
        }
        const uint8_t *d = (const uint8_t *)(p + 1); bool ok = true;
        if (p->kind == 2) { m = mp4_open(tmp, s_rot & 1 ? 1280 : 720, s_rot & 1 ? 720 : 1280, RATE, d, p->len); if (!m) fail("The card can't be written to"); }
        else if (m) ok = p->kind ? mp4_audio(m, d, p->len) : mp4_video(m, d, p->len, p->t, p->key);
        if (m && !p->kind) s_secs = (int)(p->t / 90000);
        xSemaphoreTake(s_lock, portMAX_DELAY); pktq_pop(&s_q); xSemaphoreGive(s_lock);
        if (!ok) fail("Stopped: the card is full or can't be written");
        if (m && mp4_bytes(m) > MP4_MAX) fail("Stopped: the longest a video can be");
        if (m && room && mp4_bytes(m) + 15000000ull > room) fail("Stopped: the card is almost full");
        /* Falling behind: make it smaller. Well ahead for 20 seconds: better again. */
        const int step = s_step; const uint32_t now = millis();
        if (used > STORE / 8 * (step + 1) && step < 3) { s_step = step + 1; calm = now; ESP_LOGE("video", "card slow: now %u kbit/s", (unsigned)(STEPS[step + 1] / 1000)); }
        else if (used > STORE / 20) calm = now;
        else if (step && now - calm > 20000) { s_step = step - 1; calm = now; }
    }
    if (s_phase == VIDEO_ON) s_phase = VIDEO_SAVING;
    crash_step("video: saving");
    if (m) { if (mp4_close(m, at) && !rename(tmp, name)) { photos_load(); } else { unlink(tmp); s_err = "The video couldn't be saved"; } }
    s_run = false; while (s_cam) vTaskDelay(1);               /* the camera thread may be filling a picture right now */
    vQueueDelete(s_free); vQueueDelete(s_full);
    for (auto &y : s_yuv) { heap_caps_free(y); y = nullptr; }
    heap_caps_free(s_q.b); s_q.b = nullptr;
    s_enc_done = s_mic_done = true; s_stop = true;
    crash_step("video: done"); s_phase = VIDEO_IDLE;
    vTaskDelete(NULL);
}

/* ---- loop thread --------------------------------------------------------- */
static void mic_off(void) { M5.Mic.end(); sound_return_port(); s_lent = false; }
void rec_loop(void) { if (s_lent && s_stop && s_mic_done) mic_off(); }
extern "C" void anastasia_host_video_start(void) {
    if (s_phase != VIDEO_IDLE || s_lent || anastasia_host_camera_state() != CAMERA_LIVE) return;
    s_err = nullptr; s_stop = s_run = s_poster = s_need_key = false; s_t0 = 0; s_secs = 0; s_step = 0; s_rot = camera_rotation(); s_mic_done = s_enc_done = false;
    s_phase = VIDEO_STARTING;
    if (sound_lend_port()) {
        auto c = M5.Mic.config(); c.sample_rate = RATE; c.over_sampling = 1; c.task_priority = 5; M5.Mic.config(c);   /* 48 kHz at the port, not 96 */
        s_lent = true;
        if (!M5.Mic.begin()) mic_off();
    }
    if (xTaskCreatePinnedToCore(writer_task, "vwrite", 8 * 1024, NULL, 1, NULL, 0) != pdPASS) { s_stop = true; s_mic_done = s_enc_done = true; s_err = "Not enough memory"; s_phase = VIDEO_IDLE; }
}
extern "C" void anastasia_host_video_stop(void) { s_stop = true; }
extern "C" int anastasia_host_video_state(int *secs) { if (secs) *secs = s_secs; return s_phase; }
extern "C" const char *anastasia_host_video_error(void) { return s_err; }
/* An alarm: give the speaker back now. */
void rec_yield_port(void) { if (!s_lent) return; s_stop = true; for (int i = 0; i < 400 && !s_mic_done; i++) delay(1); if (s_mic_done) mic_off(); }
