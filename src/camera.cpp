/*
 * The Tab5's camera: SC202CS over MIPI-CSI, through Espressif's esp_video (part
 * of the Arduino core's prebuilt libraries), 1280x720 at 30 fps.
 *
 * Three things are done differently from M5's demo, on purpose:
 *  - Control bus. The sensor shares its I2C wires with touch, the clock and the
 *    charger's I/O chip. M5GFX and ESP-IDF's I2C driver don't wait for each
 *    other, and auto-exposure writes to the sensor all the time. So the SCCB
 *    layer's constructor is replaced at link time (--wrap=sccb_new_i2c_io) and
 *    sensor traffic goes through M5GFX's locked I2C like everything else. It
 *    refuses every address but the sensor's: start-up probes for a dozen other
 *    camera types, some at addresses that belong to other chips here.
 *  - Clock. The demo's LEDC timer 0 is the one that drives our backlight, so
 *    the 24 MHz come from the clock router instead.
 *  - The MIPI PHY supply (LDO 3) is already on for the display: left alone.
 */
#include <Arduino.h>
#include <M5Unified.h>
#include <atomic>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
#include "anastasia_ui.h"
#include "photos.h"
#include "crash.h"
#include "photo_clean.h"
#include "record.h"
#include "driver/isp_ccm.h"
#include "driver/jpeg_encode.h"
#include "driver/ppa.h"
#include "esp_cache.h"
#include "esp_log.h"
#include "esp_cam_sensor_xclk.h"
#include "esp_sccb_i2c.h"
#include "esp_sccb_io_interface.h"
#include "esp_video_device.h"
#include "esp_video_init.h"
#include "esp_video_ioctl.h"
#include "linux/videodev2.h"

static constexpr int      CW = 1280, CH = 720;
static constexpr uint8_t  SENSOR = 0x36;
static constexpr uint32_t I2C_HZ = 400000;
static constexpr size_t   FRAME = (size_t)CW * CH * 2;

/* ---- SCCB through M5GFX's I2C ------------------------------------------- */
struct Io { esp_sccb_io_t ops; uint16_t addr; };      /* ops first: the library sees only that */
/* The sensor's amplification, read off the registers the library sets: how noisy the picture is. */
static std::atomic<int> s_ga{0}, s_gc{0}, s_gf{0x80};
static float sensor_gain(void) { return (float)((s_ga & 15) + 1) * (float)((s_gc & 7) + 1) * (float)s_gf / 128.0f; }
static esp_err_t io_write(esp_sccb_io_t *io, const uint8_t *d, size_t n, int) {
    if (((Io *)io)->addr != SENSOR) return ESP_ERR_NOT_FOUND;
    if (n == 3 && d[0] == 0x3e) { if (d[1] == 0x09) s_ga = d[2]; else if (d[1] == 0x06) s_gc = d[2]; else if (d[1] == 0x07) s_gf = d[2] < 0x80 ? 0x80 : d[2]; }
    for (int k = 0; k < 4; k++) {                     /* the library gives up on the first failure, so try again here */
        if (k) vTaskDelay(1);
        if (lgfx::i2c::transactionWrite(M5.In_I2C.getPort(), SENSOR, d, n, I2C_HZ).has_value()) return ESP_OK;
    }
    ESP_LOGE("camera", "sensor write %02x%02x failed", d[0], n > 1 ? d[1] : 0);
    return ESP_FAIL;
}
static esp_err_t io_read(esp_sccb_io_t *io, const uint8_t *w, size_t wn, uint8_t *r, size_t rn, int) {
    if (((Io *)io)->addr != SENSOR) return ESP_ERR_NOT_FOUND;
    for (int k = 0; k < 4; k++) {
        if (k) vTaskDelay(1);
        if (lgfx::i2c::transactionWriteRead(M5.In_I2C.getPort(), SENSOR, w, wn, r, rn, I2C_HZ).has_value()) return ESP_OK;
    }
    ESP_LOGE("camera", "sensor read %02x%02x failed", w[0], wn > 1 ? w[1] : 0);
    return ESP_FAIL;
}
static esp_err_t io_wv16(esp_sccb_io_t *, const uint8_t *, size_t, int) { return ESP_ERR_NOT_SUPPORTED; }
static esp_err_t io_rv16(esp_sccb_io_t *, uint8_t *, size_t, int) { return ESP_ERR_NOT_SUPPORTED; }
static esp_err_t io_del(esp_sccb_io_t *io) { free(io); return ESP_OK; }
extern "C" esp_err_t __wrap_sccb_new_i2c_io(i2c_master_bus_handle_t, const sccb_i2c_config_t *cfg, esp_sccb_io_handle_t *out) {
    Io *io = (Io *)calloc(1, sizeof(Io));
    if (!io) return ESP_ERR_NO_MEM;
    io->addr = cfg->device_address;
    io->ops.transmit_reg_a8v8 = io->ops.transmit_reg_a16v8 = io->ops.transmit_reg_a8v16 = io->ops.transmit_reg_a16v16
        = io->ops.transmit_reg_a16v32 = io->ops.transmit_reg_a16 = io_write;
    io->ops.transmit_receive_reg_a8v8 = io->ops.transmit_receive_reg_a16v8 = io->ops.transmit_receive_reg_a8v16
        = io->ops.transmit_receive_reg_a16v16 = io->ops.transmit_receive_reg_a16v32 = io->ops.transmit_receive_reg_a16 = io_read;
    io->ops.transmit_v16 = io_wv16; io->ops.receive_v16 = io_rv16; io->ops.del = io_del;
    *out = &io->ops;
    return ESP_OK;
}

/* The library asks for out-of-range values to be capped, but this driver version
 * turns them down, on every frame. So cap them before they get there. */
extern "C" esp_err_t __real_esp_isp_ccm_configure(isp_proc_handle_t proc, const esp_isp_ccm_config_t *cfg);
extern "C" esp_err_t __wrap_esp_isp_ccm_configure(isp_proc_handle_t proc, const esp_isp_ccm_config_t *cfg) {
    if (!cfg) return __real_esp_isp_ccm_configure(proc, cfg);
    esp_isp_ccm_config_t c = *cfg;
    ccm_fit(c.matrix, 3.99f, sensor_gain());
    return __real_esp_isp_ccm_configure(proc, &c);
}

/* ---- state --------------------------------------------------------------- */
static std::atomic<bool> s_want{false}, s_quit{false}, s_shoot{false}, s_busy{false};   /* want: the UI; quit: this session */
static std::atomic<int>  s_state{CAMERA_OFF}, s_rot{3}, s_latest{-1}, s_held{-1}, s_frame_rot{3};
static std::atomic<uint32_t> s_seq{0};
static uint8_t *s_fb[3];                              /* upright, mirrored preview frames */
static ppa_client_handle_t s_ppa;
static jpeg_encoder_handle_t s_enc;
static int s_mir;                                     /* PPA order for 90 degrees + mirror, see probe */

static void *psram(size_t n) { return heap_caps_aligned_calloc(128, 1, (n + 127) & ~(size_t)127, MALLOC_CAP_SPIRAM); }

/* One PPA pass: block of a CW x CH picture, turned ccw degrees, optionally mirrored. */
static bool ppa_pass(const void *in, int iw, int ih, void *out, size_t out_size, int ow, int oh, int ccw, bool mx, bool my) {
    ppa_srm_oper_config_t c = {};
    c.in.buffer = in; c.in.pic_w = c.in.block_w = iw; c.in.pic_h = c.in.block_h = ih; c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer = out; c.out.buffer_size = (out_size + 127) & ~(size_t)127; c.out.pic_w = ow; c.out.pic_h = oh;
    c.out.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.rotation_angle = ccw == 90 ? PPA_SRM_ROTATION_ANGLE_90 : ccw == 180 ? PPA_SRM_ROTATION_ANGLE_180
                     : ccw == 270 ? PPA_SRM_ROTATION_ANGLE_270 : PPA_SRM_ROTATION_ANGLE_0;
    c.scale_x = c.scale_y = 1.0f; c.mirror_x = mx; c.mirror_y = my; c.mode = PPA_TRANS_MODE_BLOCKING;
    return ppa_do_scale_rotate_mirror(s_ppa, &c) == ESP_OK;
}
/* Does mirror_x act before the 90 degree turn or after it? Ask the hardware.
 * Input 4x2 = 1 2 3 4 / 5 6 7 8. Turned ccw: 4 8 / 3 7 / 2 6 / 1 5.
 * Mirrored after turning: starts 8 4. Mirrored before: 1 5 / 2 6 ... */
static void probe_mirror(void) {
    uint16_t *in = (uint16_t *)psram(128), *out = (uint16_t *)psram(128);
    if (in && out) {
        for (int i = 0; i < 8; i++) in[i] = (uint16_t)(i + 1);
        esp_cache_msync(in, 128, ESP_CACHE_MSYNC_FLAG_DIR_C2M);
        if (ppa_pass(in, 4, 2, out, 16, 2, 4, 90, true, false)) s_mir = out[0] == 8 ? 1 : out[0] == 1 ? 2 : 0;
    }
    heap_caps_free(in); heap_caps_free(out);
}

/* The camera looks at you, so its picture is turned the other way round from
 * the screen: held with the USB-C edge down (rotation 0) the scene needs a
 * quarter turn clockwise. Upright as it is in rotation 3. */
static int upright_ccw(int r) { return r == 3 ? 0 : r == 1 ? 180 : r == 0 ? 270 : 90; }

static bool make_preview(const void *frame, void *out, int r) {
    const int ccw = upright_ccw(r); const bool side = ccw == 90 || ccw == 270;
    /* Mirrored left-right on screen, like a mirror. If the PPA mirrors before it
     * turns, left-right of the result is up-down of the input. */
    const bool mx = !side || s_mir != 2;
    return ppa_pass(frame, CW, CH, out, FRAME, side ? CH : CW, side ? CW : CH, ccw, mx, !mx);
}

static size_t encode(const void *px, size_t px_size, int w, int h, int quality, uint8_t *out, size_t cap) {
    jpeg_encode_cfg_t c = {};
    c.width = w; c.height = h; c.src_type = JPEG_ENCODE_IN_FORMAT_RGB565; c.sub_sample = JPEG_DOWN_SAMPLING_YUV420; c.image_quality = quality;
    uint32_t n = 0;
    return jpeg_encoder_process(s_enc, &c, (const uint8_t *)px, px_size, out, cap, &n) == ESP_OK ? n : 0;
}
static size_t alloc_out(uint8_t **p, size_t want) {
    jpeg_encode_memory_alloc_cfg_t m = {}; m.buffer_direction = JPEG_ENC_ALLOC_OUTPUT_BUFFER; size_t got = 0;
    *p = (uint8_t *)jpeg_alloc_encoder_mem(want, &m, &got);
    return *p ? got : 0;
}
/* Take the picture: upright, not mirrored, plus a small one for the EXIF block. */
static void shoot(const void *frame, int r) {
    const int ccw = upright_ccw(r); const bool side = ccw == 90 || ccw == 270;
    const int w = side ? CH : CW, h = side ? CW : CH, tw = side ? 80 : 160, th = side ? 160 : 80;
    uint16_t *full = (uint16_t *)psram(FRAME), *small = (uint16_t *)psram(160 * 80 * 2);
    uint8_t *jb = nullptr, *tb = nullptr; const size_t jc = alloc_out(&jb, 1024 * 1024), tc = alloc_out(&tb, 32768);
    bool ok = false;
    if (full && small && jc && tc && ppa_pass(frame, CW, CH, full, FRAME, w, h, ccw, false, false)) {
        photo_clean(full, w, h, sensor_gain());
        /* The encoder wants multiples of 16, so trim 40 off both long edges first. */
        photo_scale(full + 40 * (side ? 1 : w), side ? 640 : w, side ? h : 640, w, small, tw, th, tw);
        const size_t tn = encode(small, 160 * 80 * 2, tw, th, 75, tb, tc);
        const size_t n = encode(full, FRAME, w, h, 90, jb, jc);
        uint8_t *copy = n ? (uint8_t *)ps_malloc(n) : nullptr;
        if (copy) { memcpy(copy, jb, n); ok = photos_save(copy, n, tb, tn); }
    }
    if (!ok) log_e("camera: shot failed");
    heap_caps_free(full); heap_caps_free(small); free(jb); free(tb);
}

/* Recording: the picture as it will be seen, in the encoder's own colour format. */
static void record_as(const void *frame, int r) {
    const int ccw = upright_ccw(r); const bool side = ccw == 90 || ccw == 270; const int w = side ? CH : CW, h = side ? CW : CH;
    if (rec_needs_poster()) {                            /* a still for the album first */
        uint16_t *full = (uint16_t *)psram(FRAME); uint8_t *jb = nullptr; const size_t jc = alloc_out(&jb, 1024 * 1024); size_t n = 0;
        if (full && jc && ppa_pass(frame, CW, CH, full, FRAME, w, h, ccw, false, false)) n = encode(full, FRAME, w, h, 80, jb, jc);
        rec_poster(jb, n); heap_caps_free(full); free(jb);
        return;
    }
    uint8_t *y = rec_take(); if (!y) return;
    ppa_srm_oper_config_t c = {};
    c.in.buffer = frame; c.in.pic_w = c.in.block_w = CW; c.in.pic_h = c.in.block_h = CH; c.in.srm_cm = PPA_SRM_COLOR_MODE_RGB565;
    c.out.buffer = y; c.out.buffer_size = (REC_FRAME + 127) & ~(size_t)127; c.out.pic_w = w; c.out.pic_h = h; c.out.srm_cm = PPA_SRM_COLOR_MODE_YUV420;
    c.out.yuv_range = PPA_COLOR_RANGE_LIMIT; c.out.yuv_std = PPA_COLOR_CONV_STD_RGB_YUV_BT709;
    c.rotation_angle = ccw == 90 ? PPA_SRM_ROTATION_ANGLE_90 : ccw == 180 ? PPA_SRM_ROTATION_ANGLE_180 : ccw == 270 ? PPA_SRM_ROTATION_ANGLE_270 : PPA_SRM_ROTATION_ANGLE_0;
    c.scale_x = c.scale_y = 1.0f; c.mode = PPA_TRANS_MODE_BLOCKING;
    rec_give(y, ppa_do_scale_rotate_mirror(s_ppa, &c) == ESP_OK);
}

static void record_frame(const void *frame) { const int r = rec_rotation(); if (r >= 0) { record_as(frame, r); rec_leave(); } }
int camera_rotation(void) { return s_rot; }

/* ---- sensor and stream --------------------------------------------------- */
/* This P4 revision can't subtract the sensor's black level in its image
 * processor, which would leave dark areas pink. M5's fix: have the sensor
 * output true black itself. */
static void fix_black_level(void) {
    const int port = M5.In_I2C.getPort();
    const uint8_t rh[2] = { 0x39, 0x07 }; uint8_t v = 0;
    if (!lgfx::i2c::transactionWriteRead(port, SENSOR, rh, 2, &v, 1, I2C_HZ).has_value()) return;
    const uint8_t hi[3] = { 0x39, 0x07, (uint8_t)(v & 0xE0) }, lo[3] = { 0x39, 0x08, 0x00 };
    lgfx::i2c::transactionWrite(port, SENSOR, hi, 3, I2C_HZ); lgfx::i2c::transactionWrite(port, SENSOR, lo, 3, I2C_HZ);
}
static std::atomic<bool> s_inited{false};
static bool init_once(void) {
    if (s_inited) return true;
    crash_step("finding the sensor");
    static esp_video_init_csi_config_t csi = {};
    csi.sccb_config.init_sccb = false;
    csi.sccb_config.i2c_handle = (i2c_master_bus_handle_t)&csi;      /* only has to be non-null: see __wrap_sccb_new_i2c_io */
    csi.sccb_config.freq = I2C_HZ;
    csi.reset_pin = GPIO_NUM_NC; csi.pwdn_pin = GPIO_NUM_NC; csi.dont_init_ldo = true;
    esp_video_init_config_t cfg = {}; cfg.csi = &csi;
    const esp_err_t e = esp_video_init_with_flags(&cfg, ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP);
    if (e != ESP_OK) {
        ESP_LOGE("camera", "start: %s", esp_err_to_name(e));
        esp_video_deinit_with_flags(ESP_VIDEO_INIT_FLAGS_MIPI_CSI | ESP_VIDEO_INIT_FLAGS_ISP);
        return false;
    }
    return s_inited = true;
}

static void stream(void) {
    static constexpr int NB = 2; const int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    void *map[NB] = {}; size_t len[NB] = {}; bool on = false;
    int fd = open(ESP_VIDEO_MIPI_CSI_DEVICE_NAME, O_RDONLY);
    auto setup = [&]() -> bool {
        crash_step("opening the video device"); if (fd < 0) return false;
        crash_step("setting the picture format");
        v4l2_format f = {}; f.type = type;
        if (ioctl(fd, VIDIOC_G_FMT, &f)) return false;
        f.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB565;
        if (ioctl(fd, VIDIOC_S_FMT, &f) || ioctl(fd, VIDIOC_G_FMT, &f) || f.fmt.pix.width != CW || f.fmt.pix.height != CH) return false;
        crash_step("getting frame memory");
        timeval t = { 0, 300000 }; ioctl(fd, VIDIOC_S_DQBUF_TIMEOUT, &t);        /* so closing never hangs */
        v4l2_requestbuffers q = {}; q.count = NB; q.type = type; q.memory = V4L2_MEMORY_MMAP;
        if (ioctl(fd, VIDIOC_REQBUFS, &q) || q.count < NB) return false;
        for (int i = 0; i < NB; i++) {
            v4l2_buffer b = {}; b.type = type; b.memory = V4L2_MEMORY_MMAP; b.index = i;
            if (ioctl(fd, VIDIOC_QUERYBUF, &b) || b.length < FRAME) return false;
            void *m = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, b.m.offset);
            if (!m || m == MAP_FAILED) return false;
            map[i] = m; len[i] = b.length;
            if (ioctl(fd, VIDIOC_QBUF, &b)) return false;
        }
        crash_step("starting the stream");
        fix_black_level();
        int t2 = type; on = ioctl(fd, VIDIOC_STREAMON, &t2) == 0;
        return on;
    };
    for (auto &b : s_fb) if (!b) b = (uint8_t *)psram(FRAME);
    bool ok = s_fb[0] && s_fb[1] && s_fb[2];
    if (!ok) crash_step("getting preview memory");
    ok = ok && setup();
    int misses = 0, frames = 0;
    if (ok) crash_step("waiting for the first picture");
    while (ok && !s_quit) {
        v4l2_buffer b = {}; b.type = type; b.memory = V4L2_MEMORY_MMAP;
        if (ioctl(fd, VIDIOC_DQBUF, &b)) { if (++misses > 10) ok = false; vTaskDelay(1); continue; }   /* about 3 s without a picture */
        if (!(b.flags & V4L2_BUF_FLAG_ERROR) && b.index < NB && b.bytesused >= FRAME) {
            misses = 0;
            const int r = s_rot;
            record_frame(map[b.index]);
            if (s_shoot.exchange(false)) shoot(map[b.index], r);
            int w = 0; while (w == s_latest || w == s_held) w++;              /* neither newest nor on screen */
            if (make_preview(map[b.index], s_fb[w], r)) { s_frame_rot = r; s_latest = w; s_seq++; s_state = CAMERA_LIVE; }
            if (++frames == 1) crash_step("live, first picture"); else if (frames == 30) crash_step("live, 1 second"); 
        }
        if (ioctl(fd, VIDIOC_QBUF, &b)) ok = false;
    }
    anastasia_host_video_stop();
    if (ok) crash_step("closing");
    if (on) { int t2 = type; ioctl(fd, VIDIOC_STREAMOFF, &t2); }
    for (int i = 0; i < NB; i++) if (map[i]) munmap(map[i], len[i]);
    if (fd >= 0) { v4l2_requestbuffers q = {}; q.type = type; q.memory = V4L2_MEMORY_MMAP; ioctl(fd, VIDIOC_REQBUFS, &q); close(fd); }
    if (ok) crash_step("closed"); else s_state = CAMERA_FAILED;
}
static void camera_task(void *) {
    crash_step("preparing");
    if (!s_ppa) { ppa_client_config_t pc = {}; pc.oper_type = PPA_OPERATION_SRM; if (ppa_register_client(&pc, &s_ppa) == ESP_OK) probe_mirror(); }
    if (!s_enc) { jpeg_encode_engine_cfg_t ec = {}; ec.timeout_ms = 200; jpeg_new_encoder_engine(&ec, &s_enc); }
    if (s_ppa && s_enc && init_once()) stream(); else s_state = CAMERA_FAILED;
    /* The screen may still show the last frame: free it only once told to close. */
    while (!s_quit) vTaskDelay(pdMS_TO_TICKS(50));
    s_latest = -1;
    for (auto &b : s_fb) { heap_caps_free(b); b = nullptr; }
    s_held = -1; s_state = CAMERA_OFF; s_busy = false;
    vTaskDelete(NULL);
}

extern "C" void anastasia_host_camera_why(char *o, int len) { crash_describe_now(o, len); }

/* ---- for the UI (loop thread) -------------------------------------------- */
static void start(void) {
    static esp_cam_sensor_xclk_handle_t xclk;
    if (!xclk && esp_cam_sensor_xclk_allocate(ESP_CAM_SENSOR_XCLK_ESP_CLOCK_ROUTER, &xclk) == ESP_OK) {
        esp_cam_sensor_xclk_config_t xc = {}; xc.esp_clock_router_cfg.xclk_pin = GPIO_NUM_36; xc.esp_clock_router_cfg.xclk_freq_hz = 24000000;
        if (esp_cam_sensor_xclk_start(xclk, &xc) != ESP_OK) ESP_LOGE("camera", "no sensor clock");
    }
    if (!s_inited) {
        /* Reset the sensor now that it has a clock: bit 6 of the first I/O chip
         * (speaker and headphone chip). Charging is on the other one. */
        auto &io = M5.getIOExpander(0);
        io.digitalWrite(6, false); delay(10); io.digitalWrite(6, true); delay(20);
    }
    s_state = CAMERA_STARTING; s_shoot = false; s_latest = s_held = -1;
    s_quit = false; s_busy = true;
    if (xTaskCreatePinnedToCore(camera_task, "camera", 12 * 1024, NULL, 2, NULL, 0) != pdPASS) { s_want = s_busy = false; log_e("camera: no memory for its task"); }
}
extern "C" void anastasia_host_camera_open(void) { s_want = true; if (!s_busy) start(); }
extern "C" void anastasia_host_camera_close(void) { anastasia_host_video_stop(); s_want = false; s_quit = true; }
extern "C" int  anastasia_host_camera_state(void) {
    if (!s_want) return CAMERA_OFF;
    if (!s_busy) start();                             /* reopened while the last session was still closing */
    return s_quit ? CAMERA_STARTING : (int)s_state;
}
extern "C" void anastasia_host_camera_turn(int r) { s_rot = r; }
extern "C" void anastasia_host_camera_shoot(void) { if (s_state == CAMERA_LIVE && !s_quit) s_shoot = true; }
extern "C" const uint16_t *anastasia_host_camera_frame(uint32_t *seq) {
    *seq = s_seq;
    const int l = s_latest;
    /* A frame made for the previous orientation has the wrong shape: skip it. */
    if (!s_want || s_quit || l < 0 || ((s_frame_rot ^ s_rot) & 1)) return nullptr;
    s_held = l;
    return (const uint16_t *)s_fb[l];
}
