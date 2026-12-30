// Silences a warning inside a chip vendor header
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#include "ble_serial.h"
#include "pc.h"
#include <bt/bt_service/bt.h>
#include <furi.h>
#include <furi_hal_bt.h>
#include <furi_hal_info.h>
#include <furi_hal_power.h>
#include <furi_hal_random.h>
#include <furi_hal_rtc.h>
#include <furi_hal_usb.h>
#include <furi_hal_usb_cdc.h>
#include <gui/gui.h>
#include <input/input.h>
#include <loader/loader.h>
#include <locale/locale.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include <toolbox/md5_calc.h>
#include <toolbox/saved_struct.h>

#define CH 1 // the second port. The first stays free for qFlipper and Flippy Claude
#define FRAME_MS 100
#define LOST_MS 6000
#define LINE_MAX 240
#define RX_SIZE 1024
#define AIR_TEXT 40
#define APP_FILE "/ext/apps/USB/pc_scanner.fap"
#define NEW_FILE APP_DATA_PATH("update.tmp")
#define OLD_FILE APP_DATA_PATH("previous.fap")
#define SETTINGS_PATH APP_DATA_PATH("settings.bin")
#define SETTINGS_MAGIC 0x5C
#define SETTINGS_VERSION 19
#define SETTINGS_V1_SIZE 13 // before the start-up screen was added
#define SETTINGS_V2_SIZE 14 // before game mode was added
#define SETTINGS_V3_SIZE 17 // before codes could be cleared
#define SETTINGS_V4_SIZE 18 // before the battery warning
#define SETTINGS_V5_SIZE 19 // before the shaking tachometer
#define SETTINGS_V6_SIZE 20 // before the crash shake
#define SETTINGS_V7_SIZE 21 // before the coordinates
#define SETTINGS_V8_SIZE 23 // before the screen saver
#define SETTINGS_V9_SIZE 25 // before the navigation
#define SETTINGS_V11_SIZE 27 // before the brakes
#define SETTINGS_V12_SIZE 30 // before the leaning
#define SETTINGS_V14_SIZE 31 // before the cracks
#define SETTINGS_V15_SIZE 32 // before the fire and water
#define SETTINGS_V16_SIZE 35 // before Project Zomboid
#define SETTINGS_V17_SIZE 42 // before Smart Swap
#define SETTINGS_V18_SIZE 44 // before Project Zomboid had its own F or C
#define CLEARED_PATH APP_DATA_PATH("cleared.bin")

static const NotificationMessage message_dim_on = {
    .type = NotificationMessageTypeLedDisplayBacklightEnforceOn,
    .data.led.value = 0x30,
};
static const NotificationSequence sequence_dim_on = {&message_dim_on, NULL};

// The light, in the order of Led
static const NotificationSequence led_red = {&message_red_255, &message_green_0, &message_blue_0, &message_do_not_reset, NULL};
static const NotificationSequence led_yellow = {&message_red_255, &message_green_255, &message_blue_0, &message_do_not_reset, NULL};
static const NotificationSequence led_purple = {&message_red_255, &message_green_0, &message_blue_255, &message_do_not_reset, NULL};
static const NotificationSequence led_blue = {&message_red_0, &message_green_0, &message_blue_255, &message_do_not_reset, NULL};
static const NotificationSequence* const leds[] = {&sequence_reset_rgb, &led_red, &led_yellow, &led_purple, &led_blue};

// 0 always on, 1 dim, 2 whatever the Flipper normally does
static void set_light(NotificationApp* notify, uint8_t* now, uint8_t want) {
    if(*now == want) return;
    // 0 always on, 1 dim, 2 up to the Flipper, 3 off
    if(*now < 2) notification_message(notify, &sequence_display_backlight_enforce_auto);
    if(want == 3) notification_message(notify, &sequence_display_backlight_off);
    if(*now == 3) notification_message(notify, &sequence_display_backlight_on);
    if(want == 0) notification_message(notify, &sequence_display_backlight_enforce_on);
    if(want == 1) notification_message(notify, &sequence_dim_on);
    *now = want;
}

// Puts lines back together from the pieces that arrive
typedef struct {
    FuriStreamBuffer* rx;
    char line[LINE_MAX];
    size_t len;
    bool overlong;
} Link;

typedef struct {
    Pc pc;
    FuriMutex* mutex;
    FuriMessageQueue* queue;
    Link usb, ble;
    // A copy of what's on the screen, for showing it on the PC
    FuriMutex* screen_mutex;
    uint8_t screen[1024];
    uint8_t screen_turn;
    Air air;
} App;

typedef struct {
    Storage* storage;
    File* file;
} Saver;

bool update_io_begin(void* io) {
    Saver* s = io;
    return storage_file_open(s->file, NEW_FILE, FSAM_WRITE, FSOM_CREATE_ALWAYS);
}

bool update_io_write(void* io, const uint8_t* data, size_t n) {
    return storage_file_write(((Saver*)io)->file, data, n) == n;
}

void update_io_cancel(void* io) {
    Saver* s = io;
    storage_file_close(s->file);
    storage_common_remove(s->storage, NEW_FILE);
}

// Checks what arrived, then swaps it in. The version it replaces is kept.
static bool update_finish(Saver* s, const uint8_t* md5) {
    storage_file_close(s->file);
    uint8_t have[16], magic[4] = {0};
    bool ok = md5_calc_file(s->file, NEW_FILE, have, NULL) && memcmp(have, md5, 16) == 0;
    storage_file_close(s->file);
    if(ok && storage_file_open(s->file, NEW_FILE, FSAM_READ, FSOM_OPEN_EXISTING))
        storage_file_read(s->file, magic, 4);
    storage_file_close(s->file);
    if(memcmp(magic, "\x7F" "ELF", 4) != 0) ok = false;
    if(ok) {
        storage_common_remove(s->storage, OLD_FILE);
        FS_Error e = storage_common_rename(s->storage, APP_FILE, OLD_FILE);
        ok = e == FSE_OK || e == FSE_NOT_EXIST;
        if(ok && storage_common_rename(s->storage, NEW_FILE, APP_FILE) != FSE_OK) {
            storage_common_rename(s->storage, OLD_FILE, APP_FILE);
            ok = false;
        }
    }
    if(!ok) storage_common_remove(s->storage, NEW_FILE);
    return ok;
}

static void draw_cb(Canvas* canvas, void* ctx) {
    App* app = ctx;
    furi_mutex_acquire(app->mutex, FuriWaitForever);
    pc_draw(canvas, &app->pc);
    furi_mutex_release(app->mutex);
}

// Runs each time the Flipper has drawn something
static void screen_cb(uint8_t* data, size_t size, CanvasOrientation turn, void* ctx) {
    App* app = ctx;
    furi_mutex_acquire(app->screen_mutex, FuriWaitForever);
    memcpy(app->screen, data, size < sizeof(app->screen) ? size : sizeof(app->screen));
    app->screen_turn = turn;
    furi_mutex_release(app->screen_mutex);
}

static void input_cb(InputEvent* event, void* ctx) {
    App* app = ctx;
    furi_message_queue_put(app->queue, event, FuriWaitForever);
}

// Runs in the USB interrupt
static void usb_rx(void* ctx) {
    App* app = ctx;
    uint8_t buf[CDC_DATA_SZ];
    int32_t n = furi_hal_cdc_receive(CH, buf, sizeof(buf));
    if(n > 0) furi_stream_buffer_send(app->usb.rx, buf, n, 0);
}

// Runs on the Bluetooth thread. Returns how much more it can take.
static uint16_t ble_rx(SerialServiceEvent event, void* ctx) {
    App* app = ctx;
    if(event.event == SerialServiceEventTypeDataReceived)
        furi_stream_buffer_send(app->ble.rx, event.data.buffer, event.data.size, 0);
    return furi_stream_buffer_spaces_available(app->ble.rx);
}

static void usb_nothing(void* ctx) {
    UNUSED(ctx);
}
static void usb_state(void* ctx, CdcState state) {
    UNUSED(ctx);
    UNUSED(state);
}
static void usb_ctrl(void* ctx, CdcCtrlLine lines) {
    UNUSED(ctx);
    UNUSED(lines);
}
static void usb_config(void* ctx, struct usb_cdc_line_coding* config) {
    UNUSED(ctx);
    UNUSED(config);
}

static const CdcCallbacks usb_callbacks = {
    .tx_ep_callback = usb_nothing,
    .rx_ep_callback = usb_rx,
    .state_callback = usb_state,
    .ctrl_line_callback = usb_ctrl,
    .config_callback = usb_config,
};

static void send_job(Pc* p) {
    p->job = JobSending;
    p->job_id = 1 + furi_hal_random_get() % 60000;
    p->job_frame = p->frame;
}

// Lets the Flipper's own "loader close" command close the app
static bool on_signal(uint32_t signal, void* arg, void* ctx) {
    UNUSED(arg);
    if(signal != FuriSignalExit) return false;
    ((App*)ctx)->pc.leave = true;
    return true;
}

// Returns false when it's time to leave
static bool handle_key(Pc* p, const InputEvent* e) {
    if(saver_key(p, e->type == InputTypePress, e->type == InputTypeRelease)) return true;
    p->touched = p->frame;
    if(p->update.state != UpdateOff) {
        if(e->type == InputTypeShort && e->key == InputKeyBack &&
           p->update.state == UpdateReceiving) {
            update_io_cancel(p->io);
            p->update.state = UpdateFailed;
        }
        return true;
    }
    if(p->low_show && !pc_playing(p)) {
        if(e->type == InputTypeShort) p->low_show = false;
        return true;
    }
    if(p->live && p->booting) { // any button skips it
        if(e->type == InputTypeShort) pc_boot_end(p);
        return true;
    }
    if(p->live && p->warn && p->set[SetMessage] && p->job == JobIdle && !pc_playing(p)) {
        if(e->type == InputTypeShort) {
            p->warn = 0;
            p->testing = false;
        }
        return true;
    }
    if(p->job == JobConfirm) {
        // A restart needs a long press, so that it can't happen by accident
        InputType yes = p->fix == FixRestart ? InputTypeLong : InputTypeShort;
        if(e->key == InputKeyOk && e->type == yes) {
            send_job(p);
        } else if(e->key == InputKeyBack && e->type == InputTypeShort) {
            p->job = JobIdle;
        }
        return true;
    }
    if(p->job != JobIdle) {
        if(e->type != InputTypeShort || p->job == JobSending) return true;
        if(p->job == JobDone && p->fix == FixStop) return false;
        p->job = JobIdle;
        return true;
    }
    if(p->page == PAGE_ZOMB && p->live && (e->type == InputTypeShort || e->type == InputTypeRepeat || (e->type == InputTypeLong && e->key == InputKeyOk))) {
        const ZKey k = e->key == InputKeyUp ? ZUp : e->key == InputKeyDown ? ZDown : e->key == InputKeyLeft ? ZLeft : e->key == InputKeyRight ? ZRight : e->key == InputKeyOk ? ZOk : ZBack;
        if((e->type != InputTypeRepeat || p->z.pan) && zomb_key(p, k, e->type == InputTypeLong)) return true;
    }
    if(e->type == InputTypeLong && e->key == InputKeyOk && p->live) {
        if(p->page == PAGE_DRIVE && p->drive.view == VIEW_CODES) {
            drive_clear(p);
        } else if(p->page == PAGE_CODES) {
            Code codes[CODES];
            uint8_t n = pc_codes(p, codes, CODES);
            if(n) {
                if(p->sel >= n) p->sel = n - 1;
                pc_clear(p, &codes[p->sel]);
                if(p->sel) p->sel--;
            } else
                pc_unclear(p);
        }
        return true;
    }
    if(e->type != InputTypeShort && e->type != InputTypeRepeat) return true;
    switch(e->key) {
    case InputKeyRight:
        pc_turn(p, 1);
        break;
    case InputKeyLeft:
        pc_turn(p, -1);
        break;
    case InputKeyUp:
        if(p->page == PAGE_GRAPH) p->series = (p->series + 3) % 4;
        if(p->page == PAGE_CODES && p->sel) p->sel--;
        if(p->page == PAGE_DRIVE) drive_turn(p, -1, e->type == InputTypeRepeat);
        if(p->page == PAGE_LAPTOP && e->type == InputTypeShort) pc_laptop_key(p);
        if(p->page == PAGE_GAME && p->game.sheet) p->game.sheet--;
        if(p->page == PAGE_SETTINGS) p->set_sel = (p->set_sel + pc_rows(p->folder) - 1) % pc_rows(p->folder);
        break;
    case InputKeyDown:
        if(p->page == PAGE_GRAPH) p->series = (p->series + 1) % 4;
        if(p->page == PAGE_SETTINGS) p->set_sel = (p->set_sel + 1) % pc_rows(p->folder);
        if(p->page == PAGE_DRIVE) drive_turn(p, 1, e->type == InputTypeRepeat);
        if(p->page == PAGE_LAPTOP && e->type == InputTypeShort) pc_laptop_key(p);
        if(p->page == PAGE_GAME && p->game.sheet + 1 < recap_sheets(p)) p->game.sheet++;
        if(p->page == PAGE_CODES) {
            Code codes[CODES];
            if(p->sel + 1 < pc_codes(p, codes, CODES)) p->sel++;
        }
        break;
    case InputKeyOk:
        if(e->type != InputTypeShort || !p->live) break;
        if(p->page == PAGE_CODES) {
            Code codes[CODES];
            uint8_t n = pc_codes(p, codes, CODES);
            if(n) {
                if(p->sel >= n) p->sel = n - 1;
                p->fix = codes[p->sel].fix;
                p->job = JobConfirm;
            }
        } else if(p->page == PAGE_SETTINGS) {
            pc_open(p);
        } else if(p->page == PAGE_DRIVE) {
            if(p->drive.view != VIEW_CODES) drive_reset(&p->drive); // OK is for the codes on that one
        } else if(p->page == PAGE_LAPTOP) {
            pc_laptop_key(p);
        } else if(p->page == PAGE_GAME) {
            if(p->game.recap) game_leave(p);
        } else if(p->page == PAGE_QUIT) {
            // The page itself is the question, so one press is enough
            p->fix = FixStop;
            send_job(p);
        } else {
            pc_reset_peaks(p);
        }
        break;
    case InputKeyBack:
        return pc_close(p); // out of a folder first, and out of the app after that
    default:
        break;
    }
    return true;
}

// Reads whatever has arrived. Returns true if there was a new set of numbers.
static bool take_lines(Link* k, Pc* p) {
    uint8_t buf[64];
    size_t n;
    bool reading = false;
    while((n = furi_stream_buffer_receive(k->rx, buf, sizeof(buf), 0)) > 0) {
        for(size_t i = 0; i < n; i++) {
            if(buf[i] == '\n' || buf[i] == '\r') {
                k->line[k->len] = 0;
                if(k->len && !k->overlong && pc_parse(p, k->line)) reading = true;
                k->len = 0;
                k->overlong = false;
            } else if(k->len + 1 < sizeof(k->line)) {
                k->line[k->len++] = buf[i];
            } else {
                k->overlong = true;
            }
        }
    }
    return reading;
}

static void ease(float* needle, int32_t target) {
    *needle += ((target < 0 ? 0 : target) - *needle) * 0.35f;
}

// Version 10 is the same list, but a route opened the map unless that was switched off. Now it's the other way around.
static bool load_v10(uint8_t* saved) {
    if(!saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V11_SIZE, SETTINGS_MAGIC, 10)) return false;
    saved[SetRoute] = 0;
    return true;
}

// Version 13 is the same list, but the leaning was only on or off. On is the same as medium.
static bool load_v13(uint8_t* saved) {
    if(!saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V14_SIZE, SETTINGS_MAGIC, 13)) return false;
    if(saved[SetLean]) saved[SetLean] = 2;
    return true;
}

int32_t pc_scanner_app(void* arg) {
    UNUSED(arg);
    App* app = malloc(sizeof(App));
    pc_init(&app->pc);
    uint8_t saved[SetCount];
    memcpy(saved, app->pc.set, sizeof(saved));
    if((saved_struct_load(
            SETTINGS_PATH, saved, sizeof(saved), SETTINGS_MAGIC, SETTINGS_VERSION) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V18_SIZE, SETTINGS_MAGIC, 18) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V17_SIZE, SETTINGS_MAGIC, 17) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V16_SIZE, SETTINGS_MAGIC, 16) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V15_SIZE, SETTINGS_MAGIC, 15) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V14_SIZE, SETTINGS_MAGIC, 14) ||
        load_v13(saved) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V12_SIZE, SETTINGS_MAGIC, 12) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V11_SIZE, SETTINGS_MAGIC, 11) ||
        load_v10(saved) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V9_SIZE, SETTINGS_MAGIC, 9) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V8_SIZE, SETTINGS_MAGIC, 8) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V7_SIZE, SETTINGS_MAGIC, 7) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V6_SIZE, SETTINGS_MAGIC, 6) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V5_SIZE, SETTINGS_MAGIC, 5) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V4_SIZE, SETTINGS_MAGIC, 4) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V3_SIZE, SETTINGS_MAGIC, 3) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V2_SIZE, SETTINGS_MAGIC, 2) ||
        saved_struct_load(SETTINGS_PATH, saved, SETTINGS_V1_SIZE, SETTINGS_MAGIC, 1)) &&
       pc_settings_ok(saved))
        memcpy(app->pc.set, saved, sizeof(saved));
    else
        memcpy(saved, app->pc.set, sizeof(saved));
    // Cleared codes stay cleared when the app is closed
    uint32_t quiet[CODES];
    if(saved_struct_load(CLEARED_PATH, quiet, sizeof(quiet), SETTINGS_MAGIC, 1))
        memcpy(app->pc.quiet, quiet, sizeof(quiet));
    memcpy(quiet, app->pc.quiet, sizeof(quiet));
    app->pc.now = furi_hal_rtc_get_timestamp();
    app->mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->screen_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->queue = furi_message_queue_alloc(8, sizeof(InputEvent));
    app->usb.rx = furi_stream_buffer_alloc(RX_SIZE, 1);
    app->ble.rx = furi_stream_buffer_alloc(RX_SIZE, 1);

    Gui* gui = furi_record_open(RECORD_GUI);
    NotificationApp* notify = furi_record_open(RECORD_NOTIFICATION);

    furi_thread_set_signal_callback(furi_thread_get_current(), on_signal, app);

    // Show up as two USB ports: the usual one, and a second one just for this app.
    // qFlipper locks the USB mode while it's connected, so that has to be undone first.
    furi_hal_usb_unlock();
    furi_hal_usb_set_config(NULL, NULL); // a clean unplug, so the PC notices the change
    furi_delay_ms(300);
    bool usb_ok = furi_hal_usb_set_config(&usb_cdc_dual, NULL);
    if(usb_ok) furi_hal_cdc_set_callbacks(CH, (CdcCallbacks*)&usb_callbacks, app);

    // Bluetooth, under its own name and with its own pairing list
    Bt* bt = furi_record_open(RECORD_BT);
    bt_disconnect(bt);
    furi_delay_ms(200); // lets the radio finish saving its keys
    bt_keys_storage_set_storage_path(bt, APP_DATA_PATH(".bt.keys"));
    BleProfileSerialParams ble_params = {.device_name_prefix = "PC Scan", .mac_xor = 0x0003};
    FuriHalBleProfileBase* ble = bt_profile_start(bt, ble_profile_serial, &ble_params);
    if(ble) {
        ble_profile_serial_set_event_callback(ble, RX_SIZE, ble_rx, app);
        furi_hal_bt_start_advertising();
    }

    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, draw_cb, app);
    view_port_input_callback_set(vp, input_cb, app);
    gui_add_framebuffer_callback(gui, screen_cb, app);
    gui_add_view_port(gui, vp, GuiLayerFullscreen);
    app->pc.h12 = locale_get_time_format() == LocaleTimeFormat12h;
    uint8_t light = 2;
    set_light(notify, &light, app->pc.set[SetLight]);

    Saver saver = {.storage = furi_record_open(RECORD_STORAGE)};
    saver.file = storage_file_alloc(saver.storage);
    app->pc.io = &saver;
    uint32_t update_tick = 0, update_got = 0;
    UpdateState update_was = UpdateOff;
    // Over Bluetooth: some text the PC program reads, then maybe a piece of the screen
    uint8_t ble_said[AIR_TEXT + AIR_PIECE + 4], ble_say[sizeof(ble_said)];
    size_t ble_said_n = 0;
    uint32_t last_step = 0, last_ask = 0;

    uint16_t api_major, api_minor;
    furi_hal_info_get_api_version(&api_major, &api_minor);
    bool running = true;
    uint8_t was_led = LedOff;
    uint8_t buzzes = 0;
    uint32_t warned = 0;
    uint32_t last_good = 0, last_drive = 0, last_battery = 0, last_shake = 0, last_fx = 0;
    while(running) {
        InputEvent e;
        bool watched = last_ask && furi_get_tick() - last_ask < 2000;
        uint32_t wait = app->pc.update.state == UpdateReceiving ? 20 :
                        (drive_pull(&app->pc) || drive_swinging(&app->pc) || drive_jolting(&app->pc) || drive_shift(&app->pc)) ? 10 :
                        app->pc.drive.state == DriveOn          ? 15 :
                        watched                                 ? 8 :
                        app->pc.saver && !saver_dark(&app->pc)  ? 50 :
                                                                  FRAME_MS;
        bool got_key = furi_message_queue_get(app->queue, &e, wait) == FuriStatusOk;
        uint32_t now = furi_get_tick();
        // Animations always run at the same speed, however often this loops
        bool step = now - last_step >= FRAME_MS - 10;
        if(step) last_step = now;

        // The Flipper's own battery, every five seconds
        bool weigh = !last_battery || now - last_battery > 5000;
        int percent = 0;
        bool plugged = false;
        if(weigh) {
            last_battery = now ? now : 1;
            percent = furi_hal_power_get_pct();
            plugged = furi_hal_power_is_charging() || furi_hal_power_get_usb_voltage() > 4.0f;
        }

        furi_mutex_acquire(app->mutex, FuriWaitForever);
        Pc* p = &app->pc;
        if(weigh) pc_battery(p, percent, plugged);
        if(step) p->now = furi_hal_rtc_get_timestamp();
        if(got_key) running = handle_key(p, &e);
        bool was_lit = drive_flash(p);
        drive_tick(p, now);
        saver_tick(p);
        uint32_t valid = p->valid, drives = p->drive.count;
        bool usb_reading = take_lines(&app->usb, p);
        // Drive readings come too fast to answer each one
        bool usb_heard = p->valid - valid != p->drive.count - drives;
        bool ble_reading = take_lines(&app->ble, p);
        bool reading = usb_reading || ble_reading;
        pc_offer(p);
        bool pressed = p->remote != 0;
        if(pressed) {
            InputEvent press = {
                .key = (p->remote - 1) & 7,
                .type = p->remote > 8 ? InputTypeLong : InputTypeShort};
            p->remote = 0;
            running = handle_key(p, &press) && running;
        }
        bool ask = p->air_ask && p->update.state == UpdateOff;
        p->air_ask = false;
        if(ask) last_ask = now;
        if(p->leave) running = false;
        if(reading) p->wireless = !usb_reading;
        bool drove = p->drive.count != drives;
        if(drove) last_drive = now;
        // About 45 times a second. Any faster and the screen only smears it.
        bool shook = now - last_shake >= 20 && drive_shakes(p) &&
                     (drive_jolting(p) || drive_swinging(p) || (p->drive.view < 2 && p->set[SetShake] == SHAKE_FAST && drive_pull(p)));
        bool burning = now - last_fx >= 40 && fx_busy(p);
        if(burning) last_fx = now;
        bool blinked = drive_flash(p) != was_lit && p->page == PAGE_DRIVE;
        if(shook) {
            last_shake = now;
            p->drive.shakes++;
        }
        if(p->drive.state == DriveOn && now - last_drive > 1500) p->drive.state = DriveQuiet;
        if(reading || (drove && p->live)) last_good = now;
        if(reading) pc_check(p);
        // Follow an update from the PC
        Update* u = &p->update;
        if(u->state != update_was || u->got != update_got) {
            update_was = u->state;
            update_got = u->got;
            update_tick = now;
        }
        if(u->state != UpdateOff) last_good = now;
        if(u->state == UpdateReceiving && now - update_tick > 15000) {
            update_io_cancel(p->io);
            u->state = UpdateFailed;
        }
        if(u->state == UpdateFailed && now - update_tick > 4000) u->state = UpdateOff;
        if(u->state == UpdateDone && now - update_tick > 2500) running = false;
        bool finish = u->state == UpdateChecking;
        if(p->live && now - last_good > LOST_MS) p->live = false;
        // Both needles swing to the top once after start-up, like a car's
        if(step) {
            ease(&p->needle[0], p->booting ? 0 : p->sweep ? 100 : p->v[VCpu]);
            ease(&p->needle[1], p->booting ? 0 : p->sweep ? 100 : p->v[VGpu]);
            if(p->needle[0] > 97 && p->needle[1] > 97) p->sweep = false;
            p->frame++;
            pc_boot_tick(p);
        }
        if(p->job == JobSending && p->frame - p->job_frame > 80) {
            p->job = JobFailed;
            p->job_frame = p->frame;
        }
        // The PC program has stopped, so close this side too
        if(p->job == JobDone && p->fix == FixStop && p->frame - p->job_frame > 15) running = false;
        if((p->job == JobDone || p->job == JobFailed) && p->frame - p->job_frame > 50)
            p->job = JobIdle;
        if(!p->live && p->job != JobIdle && p->job != JobDone) p->job = JobIdle;
        // Turns through the first four pages by itself, if that's switched on
        if(p->set[SetFlip] && p->live && p->page <= PAGE_GRAPH &&
           p->frame - p->touched > p->set[SetFlip] * 50u) {
            p->page = (p->page + 1) % (PAGE_GRAPH + 1);
            p->touched = p->frame;
        }
        // A new warning starts the buzzing again
        uint32_t age = p->frame - p->warn_frame;
        pc_warn_age(p);
        bool warning = p->live && p->warn;
        if(p->warn_frame != warned) {
            warned = p->warn_frame;
            buzzes = 0;
        }
        bool wake = warning && buzzes == 0 && !pc_playing(p) && (p->set[SetFlash] || p->set[SetMessage]);
        bool pulse = warning && buzzes < 3 && age >= buzzes * 12u;
        bool buzz = pulse && p->set[SetBuzz];
        if(pulse) buzzes++;
        bool red = (warning && p->set[SetRed]) || (p->live && drive_flash(p));
        zomb_swap(p);
        uint8_t led = red ? LedRed : zomb_led(p);
        bool ping = (p->game.ping && p->live) || p->low_ping || ((p->drive.nav.ping || p->drive.brakes.ping || p->z.ping) && p->live);
        if(ping) p->game.ping = p->low_ping = p->drive.nav.ping = p->drive.brakes.ping = p->z.ping = false;
        uint8_t want_light = saver_dark(p) ? 3 : p->set[SetLight];
        // Either "nothing to do" or a request like "DO,2,1234*5C"
        char reply[64];
        int reply_len;
        bool asking = p->job == JobSending;
        const char* map = pc_wants(p);
        // The PC may not have noticed that the app was opened again, so ask for the names
        const char* unnamed = p->host[0] ? "" : " new";
        if(asking) {
            reply_len = snprintf(reply, sizeof(reply), "DO,%d,%u", p->fix, p->job_id);
            uint8_t sum = 0;
            for(int i = 0; i < reply_len; i++) sum ^= (uint8_t)reply[i];
            reply_len +=
                snprintf(reply + reply_len, sizeof(reply) - reply_len, "*%02X PCSCAN3\r\n", sum);
        } else {
            // Which firmware this is for and which version it is, so the PC can offer the right update
            reply_len = snprintf(reply, sizeof(reply), "PCSCAN3 %u " APP_VERSION "%s%s page=%u\r\n", api_major, map, unnamed, p->page);
        }
        // Over Bluetooth the PC looks at this by itself
        char text[64];
        if(u->state == UpdateReceiving || u->state == UpdateChecking) {
            int n = snprintf(text, sizeof(text), "U,%lu", u->got);
            uint8_t sum = 0;
            for(int i = 0; i < n; i++) sum ^= (uint8_t)text[i];
            snprintf(text + n, sizeof(text) - n, "*%02X PCSCAN3\r\n", sum);
        } else if(u->state == UpdateDone || u->state == UpdateFailed) {
            snprintf(text, sizeof(text), "V,%d PCSCAN3\r\n", u->state == UpdateDone);
        } else {
            if(asking)
                snprintf(text, sizeof(text), "%s", reply);
            else
                snprintf(text, sizeof(text), "PCSCAN3 %u " APP_VERSION "%s%s\r\n", api_major, map, unnamed);
        }
        if(u->state != UpdateOff) reply_len = snprintf(reply, sizeof(reply), "%s", text);
        size_t ble_n = strlen(text);
        if(ble_n > AIR_TEXT) ble_n = AIR_TEXT;
        memcpy(ble_say, text, ble_n);
        if(ask) {
            memset(ble_say + ble_n, ' ', AIR_TEXT - ble_n);
            furi_mutex_acquire(app->screen_mutex, FuriWaitForever);
            ble_n = AIR_TEXT +
                    air_reply(&app->air, p, app->screen, app->screen_turn, ble_say + AIR_TEXT);
            furi_mutex_release(app->screen_mutex);
        }
        // A piece of the screen stays until the next one is asked for, unless the text changes
        bool same = ble_said_n >= ble_n && memcmp(ble_said, ble_say, ble_n) == 0;
        bool wireless = p->wireless || ask;
        furi_mutex_release(app->mutex);

        // Answer over USB, so the PC knows it's talking to the right app
        if(usb_heard && usb_ok) furi_hal_cdc_send(CH, (uint8_t*)reply, reply_len);
        if(ble && wireless && (ask || !same)) {
            if(ble_profile_serial_tx(ble, ble_say, ble_n)) {
                memcpy(ble_said, ble_say, ble_n);
                ble_said_n = ble_n;
            }
        }
        if(finish) {
            view_port_update(vp);
            bool ok = update_finish(&saver, app->pc.update.md5);
            furi_mutex_acquire(app->mutex, FuriWaitForever);
            app->pc.update.state = ok ? UpdateDone : UpdateFailed;
            furi_mutex_release(app->mutex);
        }
        set_light(notify, &light, want_light);
        if(wake || ping) notification_message(notify, &sequence_display_backlight_on);
        if(buzz) notification_message(notify, &sequence_double_vibro);
        if(ping) notification_message(notify, &sequence_single_vibro);
        if(led != was_led) notification_message(notify, leds[led]);
        was_led = led;
        if(step || got_key || pressed || drove || shook || burning || blinked || p->saver) view_port_update(vp);
    }

    notification_message(notify, &sequence_reset_rgb);
    set_light(notify, &light, 2);
    if(memcmp(quiet, app->pc.quiet, sizeof(quiet)) != 0)
        saved_struct_save(CLEARED_PATH, app->pc.quiet, sizeof(quiet), SETTINGS_MAGIC, 1);
    if(memcmp(saved, app->pc.set, sizeof(saved)) != 0)
        saved_struct_save(
            SETTINGS_PATH, app->pc.set, sizeof(saved), SETTINGS_MAGIC, SETTINGS_VERSION);
    // Tell the PC to let go of the port, so that qFlipper can have it
    if(usb_ok && app->pc.lines) {
        static const char bye[] = "BYE PCSCAN3\r\n";
        furi_hal_cdc_send(CH, (uint8_t*)bye, sizeof(bye) - 1);
        furi_delay_ms(400);
    }
    furi_hal_cdc_set_callbacks(CH, NULL, NULL);
    furi_hal_usb_unlock();
    furi_hal_usb_set_config(NULL, NULL);
    furi_delay_ms(300);
    furi_hal_usb_set_config(&usb_cdc_single, NULL); // back to one port

    // Put the normal Bluetooth back
    if(ble) ble_profile_serial_set_event_callback(ble, 0, NULL, NULL);
    bt_disconnect(bt);
    furi_delay_ms(200);
    bt_keys_storage_set_default_path(bt);
    furi_check(bt_profile_restore_default(bt));
    furi_record_close(RECORD_BT);

    view_port_enabled_set(vp, false);
    gui_remove_view_port(gui, vp);
    gui_remove_framebuffer_callback(gui, screen_cb, app);
    view_port_free(vp);
    furi_record_close(RECORD_NOTIFICATION);
    furi_record_close(RECORD_GUI);
    if(app->pc.update.state == UpdateReceiving) update_io_cancel(&saver);
    bool restart = app->pc.update.state == UpdateDone;
    storage_file_free(saver.file);
    furi_record_close(RECORD_STORAGE);
    if(restart) {
        // Opens the new version as soon as this one has closed
        Loader* loader = furi_record_open(RECORD_LOADER);
        loader_enqueue_launch(loader, APP_FILE, NULL, LoaderDeferredLaunchFlagGui);
        furi_record_close(RECORD_LOADER);
    }
    furi_stream_buffer_free(app->usb.rx);
    furi_stream_buffer_free(app->ble.rx);
    furi_message_queue_free(app->queue);
    furi_thread_set_signal_callback(furi_thread_get_current(), NULL, NULL);
    furi_mutex_free(app->mutex);
    furi_mutex_free(app->screen_mutex);
    free(app);
    return 0;
}
