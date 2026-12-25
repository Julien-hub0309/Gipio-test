#include <furi.h>
#include <furi_hal.h>
#include <gui/gui.h>
#include <gui/elements.h>
#include <expansion/expansion.h>
#include <one_wire/one_wire_host.h>

#define MAX_LINES 40
static char lines[MAX_LINES][32];
static uint8_t count, scroll, sel, screen; /* 0 menu, 1 cablage, 2 test, 3 resultat */

#define OUT(...)                                                                \
    do {                                                                        \
        if(count < MAX_LINES) snprintf(lines[count++], sizeof(lines[0]), __VA_ARGS__); \
    } while(0)

/* ---------- soudures : broches collees au GND, au 3V3 ou entre elles ---------- */

static void test_pins(void) {
    const GpioPin* pin[] = {&gpio_ext_pa7, &gpio_ext_pa6, &gpio_ext_pa4, &gpio_ext_pb3,
        &gpio_ext_pb2, &gpio_ext_pc3, &gpio_usart_tx, &gpio_usart_rx, &gpio_ext_pc1, &gpio_ext_pc0};
    const uint8_t num[] = {2, 3, 4, 5, 6, 7, 13, 14, 15, 16};
    bool stuck[10] = {0};
    uint8_t faults = 0;

    for(uint8_t i = 0; i < 10; i++) {
        furi_hal_gpio_init(pin[i], GpioModeInput, GpioPullUp, GpioSpeedLow);
        furi_delay_ms(2);
        bool up = furi_hal_gpio_read(pin[i]);
        furi_hal_gpio_init(pin[i], GpioModeInput, GpioPullDown, GpioSpeedLow);
        furi_delay_ms(2);
        bool down = furi_hal_gpio_read(pin[i]);
        if(!up) OUT("Pin %u : tiree au GND", num[i]);
        if(down) OUT("Pin %u : tiree au 3V3", num[i]);
        if(!up || down) stuck[i] = true, faults++;
    }
    for(uint8_t i = 0; i < 10; i++) {
        if(stuck[i]) continue;
        for(uint8_t j = 0; j < 10; j++)
            furi_hal_gpio_init(pin[j], GpioModeInput, GpioPullUp, GpioSpeedLow);
        furi_hal_gpio_write(pin[i], false);
        furi_hal_gpio_init(pin[i], GpioModeOutputOpenDrain, GpioPullNo, GpioSpeedLow);
        furi_delay_ms(2);
        for(uint8_t j = i + 1; j < 10; j++) {
            if(!stuck[j] && !furi_hal_gpio_read(pin[j])) {
                OUT("Pont : pin %u - pin %u", num[i], num[j]);
                faults++;
            }
        }
    }
    for(uint8_t i = 0; i < 10; i++)
        furi_hal_gpio_init(pin[i], GpioModeAnalog, GpioPullNo, GpioSpeedLow);
    if(!faults) OUT("Aucun court-circuit");
    OUT("(ne detecte pas une");
    OUT(" soudure coupee)");
}

/* ---------- I2C ---------- */

static const char* i2c_name(uint8_t a) {
    const FuriHalI2cBusHandle* h = &furi_hal_i2c_handle_external;
    uint8_t v = 0;
    if((a == 0x76 || a == 0x77) && furi_hal_i2c_read_reg_8(h, a << 1, 0xD0, &v, 20)) {
        if(v == 0x60) return "BME280";
        if(v == 0x58) return "BMP280";
        if(v == 0x61) return "BME680";
    }
    if((a == 0x68 || a == 0x69) && furi_hal_i2c_read_reg_8(h, a << 1, 0x75, &v, 20)) {
        if(v == 0x68) return "MPU6050";
        if(v == 0x70) return "MPU6500";
        if(v == 0x71) return "MPU9250";
    }
    if(a == 0x29 && furi_hal_i2c_read_reg_8(h, a << 1, 0xC0, &v, 20) && v == 0xEE)
        return "VL53L0X";
    /* sans registre d'identite : supposition d'apres l'adresse */
    if(a == 0x3C || a == 0x3D) return "OLED SSD1306 ?";
    if(a == 0x27 || a == 0x3F) return "LCD PCF8574 ?";
    if(a >= 0x50 && a <= 0x57) return "EEPROM ?";
    if(a == 0x68) return "RTC DS3231 ?";
    if(a == 0x48) return "ADS1115/TMP ?";
    if(a == 0x40) return "INA219/HTU21 ?";
    if(a == 0x23) return "BH1750 ?";
    return "inconnu";
}

static void test_i2c(void) {
    uint8_t found = 0;
    furi_hal_i2c_acquire(&furi_hal_i2c_handle_external);
    for(uint8_t a = 0x08; a < 0x78; a++) {
        if(furi_hal_i2c_is_device_ready(&furi_hal_i2c_handle_external, a << 1, 5)) {
            OUT("0x%02X %s", a, i2c_name(a));
            found++;
        }
    }
    furi_hal_i2c_release(&furi_hal_i2c_handle_external);
    if(!found) OUT("Aucun module I2C");
}

/* ---------- SPI : CC1101 et NRF24 ---------- */

static uint8_t spi_read(uint8_t cmd) {
    uint8_t tx[2] = {cmd, 0xFF}, rx[2] = {0, 0};
    furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
    furi_hal_spi_bus_trx(&furi_hal_spi_bus_handle_external, tx, rx, 2, 50);
    furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
    return rx[1];
}

static void spi_write(uint8_t cmd, uint8_t value) {
    uint8_t tx[2] = {cmd, value};
    furi_hal_spi_acquire(&furi_hal_spi_bus_handle_external);
    furi_hal_spi_bus_tx(&furi_hal_spi_bus_handle_external, tx, 2, 50);
    furi_hal_spi_release(&furi_hal_spi_bus_handle_external);
}

static void test_spi(void) {
    furi_hal_spi_bus_handle_init(&furi_hal_spi_bus_handle_external);
    uint8_t part = spi_read(0xF0), ver = spi_read(0xF1);
    if(part == 0x00 && (ver == 0x14 || ver == 0x04)) {
        OUT("CC1101 detecte");
        OUT("Version 0x%02X", ver);
    } else {
        /* NRF24 : on ecrit le canal radio puis on le relit */
        uint8_t old = spi_read(0x05);
        spi_write(0x25, 0x4C);
        uint8_t back = spi_read(0x05);
        spi_write(0x25, old);
        if(back == 0x4C) {
            OUT("NRF24L01 detecte");
        } else {
            OUT("Ni CC1101 ni NRF24");
            OUT("Lu : %02X %02X %02X", part, ver, back);
        }
    }
    furi_hal_spi_bus_handle_deinit(&furi_hal_spi_bus_handle_external);
}

/* ---------- 1-Wire : adresse unique ---------- */

static void test_onewire(void) {
    OneWireHost* host = onewire_host_alloc(&gpio_ibutton);
    uint8_t rom[8];
    uint8_t found = 0;
    onewire_host_start(host);
    onewire_host_reset_search(host);
    while(found < 8 && onewire_host_search(host, rom, OneWireHostSearchModeNormal)) {
        const char* name = rom[0] == 0x28 ? "DS18B20" :
                           rom[0] == 0x10 ? "DS18S20" :
                           rom[0] == 0x22 ? "DS1822" :
                           rom[0] == 0x01 ? "iButton DS1990" :
                                            "1-Wire";
        OUT("%s", name);
        OUT(" %02X%02X%02X%02X%02X%02X%02X%02X",
            rom[0], rom[1], rom[2], rom[3], rom[4], rom[5], rom[6], rom[7]);
        found++;
    }
    onewire_host_stop(host);
    onewire_host_free(host);
    if(!found) OUT("Aucun composant 1-Wire");
}

/* ---------- ESP : dialogue avec le bootloader ROM ---------- */

static FuriStreamBuffer* rx_stream;

static void uart_rx(FuriHalSerialHandle* h, FuriHalSerialRxEvent ev, void* ctx) {
    UNUSED(ctx);
    if(ev & FuriHalSerialRxEventData) {
        uint8_t b = furi_hal_serial_async_rx(h);
        furi_stream_buffer_send(rx_stream, &b, 1, 0);
    }
}

/* envoie une commande (donnees sans octets C0/DB) et attend la reponse SLIP */
static bool esp_cmd(FuriHalSerialHandle* h, uint8_t op, const uint8_t* data, uint8_t len, uint32_t* value) {
    uint8_t head[9] = {0xC0, 0x00, op, len, 0, 0, 0, 0, 0};
    const uint8_t end = 0xC0;
    furi_hal_serial_tx(h, head, sizeof(head));
    for(uint8_t i = 0; i < len; i++) {
        if(data[i] == 0xC0 || data[i] == 0xDB) {
            uint8_t esc[2] = {0xDB, data[i] == 0xC0 ? 0xDC : 0xDD};
            furi_hal_serial_tx(h, esc, 2);
        } else {
            furi_hal_serial_tx(h, &data[i], 1);
        }
    }
    furi_hal_serial_tx(h, &end, 1);

    uint8_t r[16], b;
    size_t n = 0;
    bool esc = false;
    uint32_t start = furi_get_tick();
    while(furi_get_tick() - start < 200) {
        if(!furi_stream_buffer_receive(rx_stream, &b, 1, 20)) continue;
        if(b == 0xC0) {
            if(n >= 10 && r[0] == 0x01 && r[1] == op && r[8] == 0) {
                if(value) *value = r[4] | (r[5] << 8) | (r[6] << 16) | ((uint32_t)r[7] << 24);
                return true;
            }
            n = 0;
        } else if(b == 0xDB) {
            esc = true;
        } else {
            if(esc) b = b == 0xDC ? 0xC0 : 0xDB, esc = false;
            if(n < sizeof(r)) r[n++] = b;
        }
    }
    return false;
}

static bool esp_reg(FuriHalSerialHandle* h, uint32_t addr, uint32_t* v) {
    uint8_t d[4] = {addr, addr >> 8, addr >> 16, addr >> 24};
    return esp_cmd(h, 0x0A, d, 4, v);
}

typedef struct {
    uint32_t magic, mac_reg;
    const char* name;
} Chip;

static const Chip CHIPS[] = {
    {0x00F01D83, 0x3FF5A004, "ESP32"},       {0x000007C6, 0x3F41A044, "ESP32-S2"},
    {0x00000009, 0x60007044, "ESP32-S3"},    {0x6921506F, 0x60008844, "ESP32-C3"},
    {0x1B31506F, 0x60008844, "ESP32-C3"},    {0x4881606F, 0x60008844, "ESP32-C3"},
    {0x4361606F, 0x60008844, "ESP32-C3"},    {0x2CE0806F, 0x600B0844, "ESP32-C6"},
    {0xD7B73E80, 0x600B0844, "ESP32-H2"},    {0x6F51306F, 0x60008840, "ESP32-C2"},
    {0x7C41A06F, 0x60008840, "ESP32-C2"},    {0xFFF0C101, 0x3FF00050, "ESP8266"},
};

static void esp_identify(FuriHalSerialHandle* h) {
    uint8_t sync[36] = {0x07, 0x07, 0x12, 0x20};
    memset(sync + 4, 0x55, 32);
    bool ok = false;
    for(uint8_t i = 0; i < 10 && !ok; i++) ok = esp_cmd(h, 0x08, sync, sizeof(sync), NULL);
    if(!ok) {
        OUT("Pas de reponse");
        OUT("Mode BOOT actif ?");
        OUT("Verifie pins 13/14/GND");
        return;
    }
    furi_delay_ms(100);
    furi_stream_buffer_reset(rx_stream); /* le SYNC repond plusieurs fois */

    uint32_t magic = 0, lo = 0, hi = 0;
    if(!esp_reg(h, 0x40001000, &magic)) {
        OUT("Lecture du modele ratee");
        return;
    }
    const Chip* c = NULL;
    for(size_t i = 0; i < COUNT_OF(CHIPS); i++)
        if(CHIPS[i].magic == magic) c = &CHIPS[i];
    if(!c) {
        OUT("Puce ESP inconnue");
        OUT("ID %08lX", magic);
        return;
    }
    OUT("Modele : %s", c->name);
    if(!esp_reg(h, c->mac_reg, &lo) || !esp_reg(h, c->mac_reg + 4, &hi)) {
        OUT("Lecture MAC ratee");
        return;
    }
    uint8_t m[6] = {hi >> 8, hi, lo >> 24, lo >> 16, lo >> 8, lo};
    if(c->magic == 0xFFF0C101) {
        uint32_t oui = 0;
        if(!esp_reg(h, 0x3FF0005C, &oui)) {
            OUT("Lecture MAC ratee");
            return;
        }
        if(!oui) oui = ((hi >> 16) & 0xFF) ? 0xACD074 : 0x18FE34;
        m[0] = oui >> 16, m[1] = oui >> 8, m[2] = oui;
        m[3] = hi >> 8, m[4] = hi, m[5] = lo >> 24;
    }
    OUT("Adresse MAC :");
    OUT("%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

static void test_esp(void) {
    FuriHalSerialHandle* h = furi_hal_serial_control_acquire(FuriHalSerialIdUsart);
    if(!h) {
        OUT("UART occupe");
        return;
    }
    rx_stream = furi_stream_buffer_alloc(256, 1);
    furi_hal_serial_init(h, 115200);
    furi_hal_serial_async_rx_start(h, uart_rx, NULL, false);
    esp_identify(h);
    furi_hal_serial_async_rx_stop(h);
    furi_hal_serial_deinit(h);
    furi_hal_serial_control_release(h);
    furi_stream_buffer_free(rx_stream);
}

/* ---------- interface ---------- */

typedef struct {
    const char* name;
    const char* wiring[3];
    void (*run)(void);
} Test;

static const Test TESTS[] = {
    {"Soudures / courts", {"Carte NON alimentee :", "3V3 et 5V debranches", "Pins 2-7 et 13-16"}, test_pins},
    {"Modules I2C", {"SCL = 16  SDA = 15", "VCC = 9 (3V3)", "GND = 18"}, test_i2c},
    {"Radio SPI", {"MOSI 2  MISO 3", "CS 4  SCK 5", "VCC 9 (3V3)  GND 18"}, test_spi},
    {"1-Wire", {"DATA = 17  GND = 18", "VCC = 9 (3V3)", "Resistance 4.7k DATA-VCC"}, test_onewire},
    {"ESP32 : modele + MAC", {"TX/RX sur 13/14", "Tiens BOOT, tape RESET,", "relache BOOT puis OK"}, test_esp},
};
#define N_TESTS COUNT_OF(TESTS)

static void draw(Canvas* canvas, void* ctx) {
    furi_mutex_acquire(ctx, FuriWaitForever);
    canvas_clear(canvas);
    canvas_set_font(canvas, FontPrimary);
    canvas_draw_str(canvas, 2, 10, screen ? TESTS[sel].name : "GPIO Test");
    canvas_draw_line(canvas, 0, 13, 127, 13);
    canvas_set_font(canvas, FontSecondary);
    if(screen == 0) {
        for(uint8_t i = 0; i < N_TESTS; i++) {
            if(i == sel) canvas_draw_box(canvas, 0, 14 + i * 10, 128, 10);
            canvas_set_color(canvas, i == sel ? ColorWhite : ColorBlack);
            canvas_draw_str(canvas, 4, 22 + i * 10, TESTS[i].name);
            canvas_set_color(canvas, ColorBlack);
        }
    } else if(screen == 1) {
        for(uint8_t i = 0; i < 3; i++) canvas_draw_str(canvas, 2, 24 + i * 10, TESTS[sel].wiring[i]);
        elements_button_center(canvas, "Tester");
    } else if(screen == 2) {
        canvas_draw_str(canvas, 2, 30, "Test en cours...");
    } else {
        for(uint8_t i = 0; i < 5 && scroll + i < count; i++)
            canvas_draw_str(canvas, 2, 23 + i * 10, lines[scroll + i]);
        if(count > 5) elements_scrollbar_pos(canvas, 128, 14, 50, scroll, count - 4);
    }
    furi_mutex_release(ctx);
}

static void input(InputEvent* e, void* queue) {
    furi_message_queue_put(queue, e, 0);
}

int32_t gpio_test_app(void* p) {
    UNUSED(p);
    FuriMutex* mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    FuriMessageQueue* queue = furi_message_queue_alloc(8, sizeof(InputEvent));
    /* libere les pins 13/14 du service des modules d'extension */
    Expansion* expansion = furi_record_open(RECORD_EXPANSION);
    expansion_disable(expansion);

    ViewPort* vp = view_port_alloc();
    view_port_draw_callback_set(vp, draw, mutex);
    view_port_input_callback_set(vp, input, queue);
    Gui* gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(gui, vp, GuiLayerFullscreen);

    InputEvent e;
    bool running = true;
    while(running && furi_message_queue_get(queue, &e, FuriWaitForever) == FuriStatusOk) {
        if(e.type != InputTypeShort && e.type != InputTypeRepeat) continue;
        bool start = false;
        furi_mutex_acquire(mutex, FuriWaitForever);
        if(e.key == InputKeyBack) {
            if(screen) screen = 0;
            else running = false;
        } else if(e.key == InputKeyUp || e.key == InputKeyDown) {
            bool up = e.key == InputKeyUp;
            if(screen == 0) sel = (sel + (up ? N_TESTS - 1 : 1)) % N_TESTS;
            if(screen == 3 && up && scroll) scroll--;
            if(screen == 3 && !up && scroll + 5 < count) scroll++;
        } else if(e.key == InputKeyOk && e.type == InputTypeShort) {
            if(screen == 0) screen = 1;
            else start = true; /* lance ou relance le test */
        }
        if(start) screen = 2, count = 0, scroll = 0;
        furi_mutex_release(mutex);
        view_port_update(vp);
        if(start) {
            TESTS[sel].run();
            furi_mutex_acquire(mutex, FuriWaitForever);
            screen = 3;
            furi_mutex_release(mutex);
            furi_message_queue_reset(queue);
            view_port_update(vp);
        }
    }

    gui_remove_view_port(gui, vp);
    view_port_free(vp);
    furi_record_close(RECORD_GUI);
    expansion_enable(expansion);
    furi_record_close(RECORD_EXPANSION);
    furi_message_queue_free(queue);
    furi_mutex_free(mutex);
    return 0;
}
