/**
 * @file app_main.cpp
 * @brief Matter-over-Thread Multi-Endpoint-Geraet fuer den M5Stack NanoC6 (ESP32-C6).
 *
 * Ein Matter-Knoten mit sechs Endpoints -> in Home Assistant sechs Entitaeten:
 *   EP1  On/Off Plug-in Unit (0x010A)  -> switch. Relais an Grove-G1 (GPIO1).
 *   EP2  Extended Color Light (0x010D) -> light mit Farbe/Helligkeit. Treibt die
 *        WS2812-RGB (GPIO20, Versorgung ueber GPIO19=high) via esp-matter led_driver.
 *   EP3  Generic Switch (0x000F)       -> event-Entitaet. Der Boot-Button (GPIO9)
 *        sendet Matter-Tastenereignisse (InitialPress/ShortRelease/LongPress).
 *        Sehr langer Druck (>= 5 s) loest weiterhin einen Factory-Reset aus.
 *   EP4  Temperature Sensor (0x0302)   -> sensor (°C). Interner Die-Sensor des C6.
 *   EP5  On/Off Plug-in Unit (0x010A)  -> switch. Zweites Relais an Grove-G2 (GPIO2).
 *   EP6  On/Off Light (0x0100)         -> light. Blaue On-Board-LED (GPIO7), eigene
 *        schaltbare Entitaet (nicht mehr an EP1 gekoppelt).
 *
 * Modelliert auf esp-matter/examples/{light,generic_switch,sensors}. Der Transport
 * (Thread statt WiFi) kommt aus sdkconfig.defaults.esp32c6, nicht aus dem Code.
 *
 * Build-, Flash- und Commissioning-Schritte: siehe doc/QUICKSTART.md und
 * doc/HOME_ASSISTANT.md (Setup der Toolchain: doc/SETUP.md).
 */

#include <esp_err.h>
#include <esp_log.h>
#include <nvs_flash.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <driver/gpio.h>
#include <driver/temperature_sensor.h>

#include <esp_matter.h>
#include <esp_matter_console.h>
#include <led_driver.h>

#include <app/server/CommissioningWindowManager.h>
#include <app/server/Server.h>
#include <platform/CHIPDeviceLayer.h>

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
// Deklariert set_openthread_platform_config() + esp_openthread_platform_config_t.
#include <platform/ESP32/OpenthreadLauncher.h>
#endif

#include <cstdlib>   // abort()

// ABORT_APP_ON_FAILURE liegt sonst in examples/common/utils/common_macros.h,
// dessen Include-Pfad hier nicht eingebunden ist -> lokal definiert.
#ifndef ABORT_APP_ON_FAILURE
#define ABORT_APP_ON_FAILURE(x, ...) do {           \
        if (!(x)) {                                 \
            __VA_ARGS__;                            \
            vTaskDelay(5000 / portTICK_PERIOD_MS);  \
            abort();                                \
        }                                           \
    } while (0)
#endif

// Attributwert-Umrechnung Matter <-> led_driver (wie esp-matter/examples/light).
#define REMAP_TO_RANGE(value, from, to)  (((value) * (to)) / (from))
#define MATTER_BRIGHTNESS       255
#define MATTER_HUE              255
#define MATTER_SATURATION       255
#define STANDARD_BRIGHTNESS     100
#define STANDARD_HUE            360
#define STANDARD_SATURATION     100

static const char *TAG = "nanoc6_matter_switch";

// ---- NanoC6 Pinbelegung ----------------------------------------------------
#define NANO_C6_RELAY_GPIO      GPIO_NUM_1   // Grove-G1 -> externes Relais/MOSFET (EP1)
#define NANO_C6_RELAY2_GPIO     GPIO_NUM_2   // Grove-G2 -> externes Relais/MOSFET (EP5)
#define NANO_C6_BLUE_LED_GPIO   GPIO_NUM_7   // blaue On-Board-LED, eigene Entitaet (EP6)
#define NANO_C6_BTN_GPIO        GPIO_NUM_9   // Boot-Button (aktiv low)
#define NANO_C6_RGB_PWR_GPIO    GPIO_NUM_19  // WS2812-Versorgung (high = an)
#define NANO_C6_RGB_DATA_GPIO   GPIO_NUM_20  // WS2812-Datenleitung
#define BTN_LONGPRESS_MS        1000         // >= 1 s -> LongPress-Event
#define BTN_FACTORY_MS          5000         // >= 5 s -> Factory-Reset

// Der interne Sensor misst die CHIP-(Die-)Temperatur; durch Eigenerwaermung liegt
// sie ueber der Umgebungstemperatur. Dieser Offset (in °C) wird abgezogen, bevor der
// Wert als Matter-MeasuredValue gemeldet wird. WICHTIG: an einer Referenz kalibrieren
// (im Log erscheint die=... roh vs reported=...). Messbereich (-10,80) ist bereits der
// ±1 °C-Sweetspot von ESP-IDF und wird NICHT verengt (engere Bereiche sind ungenauer).
#define NANO_C6_TEMP_OFFSET_C   8.0f

using namespace esp_matter;
using namespace esp_matter::attribute;
using namespace esp_matter::endpoint;
using namespace chip::app::Clusters;

static uint16_t s_plug_endpoint_id   = 0;   // EP1 On/Off Plug-in Unit (Relais G1)
static uint16_t s_light_endpoint_id  = 0;   // EP2 Extended Color Light (WS2812)
static uint16_t s_switch_endpoint_id = 0;   // EP3 Generic Switch (Button)
static uint16_t s_temp_endpoint_id   = 0;   // EP4 Temperature Sensor
static uint16_t s_plug2_endpoint_id  = 0;   // EP5 On/Off Plug-in Unit (Relais G2)
static uint16_t s_led_endpoint_id    = 0;   // EP6 On/Off Light (blaue LED)

static led_driver_handle_t s_led_handle = NULL;
static temperature_sensor_handle_t s_tsens = NULL;

// Letzte CurrentX/CurrentY des WS2812 (EP2). X und Y kommen als getrennte
// Attribut-Updates -> jeweils den anderen Wert mitgeben.
static uint16_t s_color_x = 0;
static uint16_t s_color_y = 0;
static uint16_t s_color_temp = 0;   // letzte ColorTemperatureMireds

// Aktiver Farbmodus. Wichtig, weil der ws2812-Treiber beim Dimmen
// (led_driver_set_brightness) IMMER aus current_HS neu rechnet und dabei eine
// zuvor per XY/Temperatur gesetzte Farbe verwirft (Sprung auf Rot). Nach jeder
// Helligkeitsaenderung muss die Farbe daher im aktiven Modus neu angewandt werden.
enum class ColorApplyMode : uint8_t { HueSat, XY, Temp };
static ColorApplyMode s_color_mode = ColorApplyMode::HueSat;

// ---- Schaltausgaenge (je eigener Endpoint) ---------------------------------
static void set_relay1(bool on)   // EP1 -> Grove-G1
{
    gpio_set_level(NANO_C6_RELAY_GPIO, on ? 1 : 0);   // Relais aktiv-high; ggf. invertieren
    ESP_LOGI(TAG, "Relay G1 -> %s", on ? "ON" : "OFF");
}

static void set_relay2(bool on)   // EP5 -> Grove-G2
{
    gpio_set_level(NANO_C6_RELAY2_GPIO, on ? 1 : 0);
    ESP_LOGI(TAG, "Relay G2 -> %s", on ? "ON" : "OFF");
}

static void set_blue_led(bool on) // EP6 -> On-Board-LED
{
    gpio_set_level(NANO_C6_BLUE_LED_GPIO, on ? 1 : 0);
    ESP_LOGI(TAG, "Blue LED -> %s", on ? "ON" : "OFF");
}

// ---- EP2: WS2812 aus Matter-Attributen nachfuehren -------------------------
static void light_set_power(esp_matter_attr_val_t *val)
{
    led_driver_set_power(s_led_handle, val->val.b);
}
static void light_set_brightness(esp_matter_attr_val_t *val)
{
    led_driver_set_brightness(s_led_handle,
        REMAP_TO_RANGE(val->val.u8, MATTER_BRIGHTNESS, STANDARD_BRIGHTNESS));
}
static void light_set_hue(esp_matter_attr_val_t *val)
{
    s_color_mode = ColorApplyMode::HueSat;
    led_driver_set_hue(s_led_handle,
        REMAP_TO_RANGE(val->val.u8, MATTER_HUE, STANDARD_HUE));
}
static void light_set_saturation(esp_matter_attr_val_t *val)
{
    s_color_mode = ColorApplyMode::HueSat;
    led_driver_set_saturation(s_led_handle,
        REMAP_TO_RANGE(val->val.u8, MATTER_SATURATION, STANDARD_SATURATION));
}

// Farbe im aktiven Modus neu anwenden (nach einer Helligkeitsaenderung noetig,
// s. Kommentar bei s_color_mode). HueSat braucht nichts: led_driver_set_brightness
// rechnet dort bereits korrekt aus current_HS.
static void light_reapply_color(void)
{
    switch (s_color_mode) {
    case ColorApplyMode::XY:
        led_driver_set_xy(s_led_handle, s_color_x, s_color_y);
        break;
    case ColorApplyMode::Temp:
        led_driver_set_temperature(s_led_handle, s_color_temp);
        break;
    default:
        break;
    }
}

// WS2812 auf die aktuell gespeicherten Attributwerte setzen (nach dem Start).
static void light_apply_defaults(void)
{
    esp_matter_attr_val_t val = esp_matter_invalid(NULL);
    attribute_t *attr;

    attr = attribute::get(s_light_endpoint_id, LevelControl::Id,
                          LevelControl::Attributes::CurrentLevel::Id);
    if (attr) { attribute::get_val(attr, &val); light_set_brightness(&val); }

    // Farbe je nach gespeichertem ColorMode wiederherstellen (Hue/Sat, XY oder CT).
    uint8_t color_mode = (uint8_t)ColorControl::ColorMode::kCurrentHueAndCurrentSaturation;
    attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                          ColorControl::Attributes::ColorMode::Id);
    if (attr) { attribute::get_val(attr, &val); color_mode = val.val.u8; }

    if (color_mode == (uint8_t)ColorControl::ColorMode::kCurrentXAndCurrentY) {
        s_color_mode = ColorApplyMode::XY;
        attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                              ColorControl::Attributes::CurrentX::Id);
        if (attr) { attribute::get_val(attr, &val); s_color_x = val.val.u16; }
        attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                              ColorControl::Attributes::CurrentY::Id);
        if (attr) { attribute::get_val(attr, &val); s_color_y = val.val.u16; }
        led_driver_set_xy(s_led_handle, s_color_x, s_color_y);
    } else if (color_mode == (uint8_t)ColorControl::ColorMode::kColorTemperature) {
        s_color_mode = ColorApplyMode::Temp;
        attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                              ColorControl::Attributes::ColorTemperatureMireds::Id);
        if (attr) { attribute::get_val(attr, &val); s_color_temp = val.val.u16; }
        led_driver_set_temperature(s_led_handle, s_color_temp);
    } else {
        s_color_mode = ColorApplyMode::HueSat;
        attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                              ColorControl::Attributes::CurrentHue::Id);
        if (attr) { attribute::get_val(attr, &val); light_set_hue(&val); }

        attr = attribute::get(s_light_endpoint_id, ColorControl::Id,
                              ColorControl::Attributes::CurrentSaturation::Id);
        if (attr) { attribute::get_val(attr, &val); light_set_saturation(&val); }
    }

    attr = attribute::get(s_light_endpoint_id, OnOff::Id,
                          OnOff::Attributes::OnOff::Id);
    if (attr) { attribute::get_val(attr, &val); light_set_power(&val); }
}

// ---- Matter-Callbacks ------------------------------------------------------
static void app_event_cb(const ChipDeviceEvent *event, intptr_t arg)
{
    switch (event->Type) {
    case chip::DeviceLayer::DeviceEventType::kCommissioningComplete:
        ESP_LOGI(TAG, "Commissioning complete");
        break;
    case chip::DeviceLayer::DeviceEventType::kThreadConnectivityChange:
        ESP_LOGI(TAG, "Thread connectivity changed");
        break;
    case chip::DeviceLayer::DeviceEventType::kInterfaceIpAddressChanged:
        ESP_LOGI(TAG, "IPv6 address assigned");
        break;
    case chip::DeviceLayer::DeviceEventType::kFabricRemoved: {
        ESP_LOGI(TAG, "Fabric removed; reopening commissioning window if last");
        if (chip::Server::GetInstance().GetFabricTable().FabricCount() == 0) {
            chip::CommissioningWindowManager &mgr =
                chip::Server::GetInstance().GetCommissioningWindowManager();
            constexpr auto kTimeout = chip::System::Clock::Seconds16(300);
            if (!mgr.IsCommissioningWindowOpen()) {
                CHIP_ERROR cw_err = mgr.OpenBasicCommissioningWindow(
                    kTimeout,
                    chip::CommissioningWindowAdvertisement::kDnssdOnly);
                if (cw_err != CHIP_NO_ERROR) {
                    ESP_LOGE(TAG, "Reopening commissioning window failed: %" CHIP_ERROR_FORMAT,
                             cw_err.Format());
                }
            }
        }
        break;
    }
    default:
        break;
    }
}

static esp_err_t app_identification_cb(identification::callback_type_t type,
                                       uint16_t endpoint_id, uint8_t effect_id,
                                       uint8_t effect_variant, void *priv_data)
{
    ESP_LOGI(TAG, "Identify cb: type %u, effect %u/%u on ep %u",
             (unsigned)type, effect_id, effect_variant, endpoint_id);
    return ESP_OK;
}

// Treiber-Hook: Attributaenderungen auf die Hardware spiegeln.
static esp_err_t app_attribute_update_cb(attribute::callback_type_t type,
                                         uint16_t endpoint_id, uint32_t cluster_id,
                                         uint32_t attribute_id,
                                         esp_matter_attr_val_t *val, void *priv_data)
{
    if (type != attribute::PRE_UPDATE) {
        return ESP_OK;
    }

    // On/Off-Endpoints -> jeweiliger GPIO
    if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id) {
        if (endpoint_id == s_plug_endpoint_id)  { set_relay1(val->val.b);   return ESP_OK; }
        if (endpoint_id == s_plug2_endpoint_id) { set_relay2(val->val.b);   return ESP_OK; }
        if (endpoint_id == s_led_endpoint_id)   { set_blue_led(val->val.b); return ESP_OK; }
    }

    // EP2: On/Off, Level, Color -> WS2812
    if (endpoint_id == s_light_endpoint_id) {
        if (cluster_id == OnOff::Id && attribute_id == OnOff::Attributes::OnOff::Id) {
            light_set_power(val);
        } else if (cluster_id == LevelControl::Id &&
                   attribute_id == LevelControl::Attributes::CurrentLevel::Id) {
            // set_brightness rechnet aus current_HS -> danach aktive Farbe (XY/CT)
            // neu anwenden, sonst springt sie beim Dimmen auf Rot.
            light_set_brightness(val);
            light_reapply_color();
        } else if (cluster_id == ColorControl::Id) {
            if (attribute_id == ColorControl::Attributes::CurrentHue::Id) {
                light_set_hue(val);
            } else if (attribute_id == ColorControl::Attributes::CurrentSaturation::Id) {
                light_set_saturation(val);
            } else if (attribute_id == ColorControl::Attributes::CurrentX::Id) {
                // HA setzt Farben ueber XY (MoveToColor), nicht ueber Hue/Sat.
                s_color_mode = ColorApplyMode::XY;
                s_color_x = val->val.u16;
                led_driver_set_xy(s_led_handle, s_color_x, s_color_y);
            } else if (attribute_id == ColorControl::Attributes::CurrentY::Id) {
                s_color_mode = ColorApplyMode::XY;
                s_color_y = val->val.u16;
                led_driver_set_xy(s_led_handle, s_color_x, s_color_y);
            } else if (attribute_id == ColorControl::Attributes::ColorTemperatureMireds::Id) {
                s_color_mode = ColorApplyMode::Temp;
                s_color_temp = val->val.u16;
                led_driver_set_temperature(s_led_handle, s_color_temp);
            }
        }
    }
    return ESP_OK;
}

// ---- EP3: Button -> Matter Generic-Switch-Events ---------------------------
static void switch_send_initial_press(void)
{
    uint16_t ep = s_switch_endpoint_id;
    chip::DeviceLayer::SystemLayer().ScheduleLambda([ep]() {
        cluster::switch_cluster::event::send_initial_press(ep, 1);
    });
}
static void switch_send_short_release(void)
{
    uint16_t ep = s_switch_endpoint_id;
    chip::DeviceLayer::SystemLayer().ScheduleLambda([ep]() {
        cluster::switch_cluster::event::send_short_release(ep, 0);
    });
}
static void switch_send_long_press(void)
{
    uint16_t ep = s_switch_endpoint_id;
    chip::DeviceLayer::SystemLayer().ScheduleLambda([ep]() {
        cluster::switch_cluster::event::send_long_press(ep, 1);
        cluster::switch_cluster::event::send_long_release(ep, 0);
    });
}

// ---- GPIO / Button ---------------------------------------------------------
static void gpio_init(void)
{
    gpio_config_t out = {};
    out.pin_bit_mask = (1ULL << NANO_C6_BLUE_LED_GPIO) |
                       (1ULL << NANO_C6_RELAY_GPIO)    |
                       (1ULL << NANO_C6_RELAY2_GPIO)   |
                       (1ULL << NANO_C6_RGB_PWR_GPIO);
    out.mode = GPIO_MODE_OUTPUT;
    gpio_config(&out);
    gpio_set_level(NANO_C6_BLUE_LED_GPIO, 0);
    gpio_set_level(NANO_C6_RELAY_GPIO, 0);
    gpio_set_level(NANO_C6_RELAY2_GPIO, 0);
    gpio_set_level(NANO_C6_RGB_PWR_GPIO, 1);   // WS2812 mit Strom versorgen

    // Die blaue LED zieht ~23 mA (3,3 V, 22 Ω); der Default-Drive (~20 mA, PAD_DRIVER=2)
    // ist grenzwertig -> maximale Treiberstaerke (PAD_DRIVER=3, ~40 mA) fuer volle,
    // stabile Helligkeit. Relais treiben nur einen hochohmigen Modul-Eingang -> Default reicht.
    gpio_set_drive_capability(NANO_C6_BLUE_LED_GPIO, GPIO_DRIVE_CAP_3);

    gpio_config_t btn = {};
    btn.pin_bit_mask = 1ULL << NANO_C6_BTN_GPIO;
    btn.mode         = GPIO_MODE_INPUT;
    btn.pull_up_en   = GPIO_PULLUP_ENABLE;     // Button ist aktiv low
    gpio_config(&btn);
}

static void button_task(void *arg)
{
    bool last = true;                 // gedrueckt = false (aktiv low)
    int64_t press_start = 0;
    const TickType_t poll = pdMS_TO_TICKS(20);

    while (true) {
        bool level = gpio_get_level(NANO_C6_BTN_GPIO);   // 1 = losgelassen
        int64_t now = esp_log_timestamp();               // ms seit Boot

        if (last && !level) {            // fallende Flanke: Druck beginnt
            press_start = now;
            switch_send_initial_press();
        } else if (!last && level) {     // steigende Flanke: losgelassen
            int64_t held = now - press_start;
            if (held >= BTN_FACTORY_MS) {
                ESP_LOGW(TAG, "Very long press -> factory reset");
                esp_matter::factory_reset();
            } else if (held >= BTN_LONGPRESS_MS) {
                switch_send_long_press();
            } else if (held > 30) {      // Entprellung
                switch_send_short_release();
            }
        }
        last = level;
        vTaskDelay(poll);
    }
}

// ---- EP4: Interner Temperatursensor ----------------------------------------
static void temperature_task(void *arg)
{
    const TickType_t period = pdMS_TO_TICKS(30000);   // alle 30 s
    while (true) {
        float die_c = 0.0f;
        if (temperature_sensor_get_celsius(s_tsens, &die_c) == ESP_OK) {
            // Die-Temperatur um den Eigenerwaermungs-Offset bereinigen -> Naeherung Umgebung.
            float reported_c = die_c - NANO_C6_TEMP_OFFSET_C;
            int16_t raw = (int16_t)(reported_c * 100);   // MeasuredValue: 0,01 °C
            uint16_t ep = s_temp_endpoint_id;
            // Update auf dem Matter-Thread, vorhandenen (nullable) Attributwert uebernehmen
            // und nur den i16 setzen (Muster aus esp-matter/examples/sensors).
            chip::DeviceLayer::SystemLayer().ScheduleLambda([ep, raw]() {
                attribute_t *attr = attribute::get(ep, TemperatureMeasurement::Id,
                                                   TemperatureMeasurement::Attributes::MeasuredValue::Id);
                if (!attr) { return; }
                esp_matter_attr_val_t val;
                attribute::get_val(attr, &val);
                val.val.i16 = raw;
                attribute::update(ep, TemperatureMeasurement::Id,
                                  TemperatureMeasurement::Attributes::MeasuredValue::Id, &val);
            });
            ESP_LOGI(TAG, "Temp: die=%.2f °C -> reported=%.2f °C (offset %.1f)",
                     die_c, reported_c, (double)NANO_C6_TEMP_OFFSET_C);
        }
        vTaskDelay(period);
    }
}

// ---- Einstieg --------------------------------------------------------------
extern "C" void app_main(void)
{
    // NVS initialisieren (Matter speichert hier Fabrics/Schluessel)
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    gpio_init();

    // WS2812-Treiber (nach RGB-Power-Enable). Ein Pixel auf GPIO20.
    led_driver_config_t led_cfg = {};
    led_cfg.gpio    = NANO_C6_RGB_DATA_GPIO;
    led_cfg.channel = 0;
    s_led_handle = led_driver_init(&led_cfg);

    // Interner Temperatursensor (Betriebsbereich grob abdecken).
    temperature_sensor_config_t tsens_cfg = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
    if (temperature_sensor_install(&tsens_cfg, &s_tsens) == ESP_OK) {
        temperature_sensor_enable(s_tsens);
    }

    // --- Matter-Knoten + Endpoints anlegen ---
    node::config_t node_config;
    // Geraetename (NodeLabel, Basic Information) -> HA zeigt ihn als Geraetenamen.
    // In HA jederzeit umbenennbar; betrifft das Geraet, nicht die einzelnen Entitaeten.
    snprintf(node_config.root_node.basic_information.node_label,
             sizeof(node_config.root_node.basic_information.node_label), "NanoC6");
    node_t *node = node::create(&node_config, app_attribute_update_cb,
                                app_identification_cb);
    ABORT_APP_ON_FAILURE(node != nullptr,
                         ESP_LOGE(TAG, "Failed to create Matter node"));

    // EP1: On/Off Plug-in Unit
    on_off_plug_in_unit::config_t plug_config;
    plug_config.on_off.on_off = false;
    endpoint_t *plug_ep = on_off_plug_in_unit::create(node, &plug_config,
                                                      ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(plug_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create plug-in endpoint"));
    s_plug_endpoint_id = endpoint::get_id(plug_ep);

    // EP2: Extended Color Light (Standardmodus Hue/Saturation fuer HA-Farbwahl)
    extended_color_light::config_t light_config;
    light_config.color_control.color_mode =
        (uint8_t)ColorControl::ColorMode::kCurrentHueAndCurrentSaturation;
    light_config.color_control.enhanced_color_mode =
        (uint8_t)ColorControl::ColorMode::kCurrentHueAndCurrentSaturation;
    endpoint_t *light_ep = extended_color_light::create(node, &light_config,
                                                        ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(light_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create light endpoint"));
    s_light_endpoint_id = endpoint::get_id(light_ep);

    // EP3: Generic Switch (momentary, mit Release + LongPress)
    generic_switch::config_t switch_config;
    switch_config.switch_cluster.number_of_positions = 2;
    switch_config.switch_cluster.feature_flags =
        cluster::switch_cluster::feature::momentary_switch::get_id();
    endpoint_t *switch_ep = generic_switch::create(node, &switch_config,
                                                   ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(switch_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create switch endpoint"));
    s_switch_endpoint_id = endpoint::get_id(switch_ep);
    // Release- + LongPress-Features nachruesten -> ShortRelease/LongPress/LongRelease
    cluster_t *switch_cl = cluster::get(switch_ep, Switch::Id);
    cluster::switch_cluster::feature::momentary_switch_release::add(switch_cl);
    cluster::switch_cluster::feature::momentary_switch_long_press::add(switch_cl);

    // EP4: Temperature Sensor. Startwerte NICHT null lassen -> HA liest schon beim
    // Interview einen gueltigen Wert und legt den Sensor sicher an (null verhinderte
    // bisher die Entitaets-Erzeugung). Min/Max = SoC-Bereich (-40..125 °C).
    temperature_sensor::config_t temp_config;
    int16_t init_val = 2000;   // 20,00 °C Fallback bis zur 1. Messung
    if (s_tsens) {
        float c = 20.0f;
        if (temperature_sensor_get_celsius(s_tsens, &c) == ESP_OK) {
            init_val = (int16_t)((c - NANO_C6_TEMP_OFFSET_C) * 100);
        }
    }
    temp_config.temperature_measurement.measured_value     = nullable<int16_t>(init_val);
    temp_config.temperature_measurement.min_measured_value  = nullable<int16_t>((int16_t)-4000);
    temp_config.temperature_measurement.max_measured_value  = nullable<int16_t>((int16_t)12500);
    endpoint_t *temp_ep = temperature_sensor::create(node, &temp_config,
                                                     ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(temp_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create temperature endpoint"));
    s_temp_endpoint_id = endpoint::get_id(temp_ep);

    // EP5: On/Off Plug-in Unit (zweites Relais an Grove-G2)
    on_off_plug_in_unit::config_t plug2_config;
    plug2_config.on_off.on_off = false;
    endpoint_t *plug2_ep = on_off_plug_in_unit::create(node, &plug2_config,
                                                       ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(plug2_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create plug-in endpoint 2"));
    s_plug2_endpoint_id = endpoint::get_id(plug2_ep);

    // EP6: On/Off Light (blaue On-Board-LED als eigene Entitaet)
    on_off_light::config_t led_config;
    led_config.on_off.on_off = false;
    endpoint_t *led_ep = on_off_light::create(node, &led_config,
                                              ENDPOINT_FLAG_NONE, NULL);
    ABORT_APP_ON_FAILURE(led_ep != nullptr,
                         ESP_LOGE(TAG, "Failed to create LED endpoint"));
    s_led_endpoint_id = endpoint::get_id(led_ep);

    ESP_LOGI(TAG, "Endpoints -> plug=%u light=%u switch=%u temp=%u plug2=%u led=%u",
             s_plug_endpoint_id, s_light_endpoint_id, s_switch_endpoint_id,
             s_temp_endpoint_id, s_plug2_endpoint_id, s_led_endpoint_id);

#if CHIP_DEVICE_CONFIG_ENABLE_THREAD
    // OpenThread-Plattformkonfiguration setzen, BEVOR der Matter-Stack startet.
    // Ohne diese schlaegt openthread_init_stack() mit assert(s_platform_config)
    // fehl -> Panic + Reboot-Loop. NanoC6 = natives 15.4-Radio, kein Host/RCP.
    esp_openthread_platform_config_t ot_config = {
        .radio_config = { .radio_mode = RADIO_MODE_NATIVE },
        .host_config  = { .host_connection_mode = HOST_CONNECTION_MODE_NONE },
        .port_config  = {
            .storage_partition_name = "nvs",
            .netif_queue_size = 10,
            .task_queue_size  = 10,
        },
    };
    set_openthread_platform_config(&ot_config);
#endif

    // Matter-Stack starten (Thread-Transport kommt aus sdkconfig)
    err = esp_matter::start(app_event_cb);
    ABORT_APP_ON_FAILURE(err == ESP_OK,
                         ESP_LOGE(TAG, "Failed to start Matter, err:%d", err));

    // WS2812 auf die persistierten Attributwerte bringen
    light_apply_defaults();

#if CONFIG_ENABLE_CHIP_SHELL
    esp_matter::console::diagnostics_register_commands();
    esp_matter::console::init();
#endif

    xTaskCreate(button_task, "button", 4096, NULL, 5, NULL);
    if (s_tsens) {
        xTaskCreate(temperature_task, "temp", 3072, NULL, 4, NULL);
    }

    ESP_LOGI(TAG, "NanoC6 Matter-over-Thread multi-endpoint up. "
                  "Onboarding-Codes erscheinen oben im Log.");
}
