#include "SevenSegment.h"
#include "OTA.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include <rom/ets_sys.h>
#include "esp_log.h"
#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "KeyValue.h"
#include "Buzzer.h"
#include "freertos/semphr.h"
#include "Keyboard.h"
#include "GPIOPins.h"
#include "LoraNetwork.h"
#include "TimepanelClient.h"
#include "Timer.h"
#include <stdio.h>
#include <string.h>

const char *SEVEN_SEGMENT_TAG = "SevenSegment";

extern QueueHandle_t sevenSegmentQueue;
extern QueueHandle_t resetQueue;
extern QueueHandle_t buzzerQueue;
extern TaskHandle_t buttonTask;

static esp_lcd_touch_handle_t touch = NULL;
static lv_obj_t *avatar;

/* LCD IO and panel */
static esp_lcd_panel_io_handle_t lcd_io = NULL;
static esp_lcd_panel_handle_t lcd_panel = NULL;

/* LVGL display and touch */
static lv_display_t *lvgl_disp = NULL;

/* UI elements */
static lv_obj_t *splash_screen = NULL;
static lv_obj_t *timing_screen = NULL;
static lv_obj_t *pc_programm_screen = NULL;
static lv_obj_t *parcours_intro_screen = NULL;
static lv_obj_t *parcours_intro_label = NULL;
static lv_obj_t *parcours_progress_fill = NULL;
static lv_obj_t *top_label = NULL;
static lv_obj_t *bottom_label = NULL;
static lv_obj_t *reset_button = NULL;
static lv_obj_t *fist_image = NULL;
static lv_obj_t *hand_image = NULL;
static lv_obj_t *refusals = NULL;
static lv_obj_t *faults = NULL;
static lv_obj_t *start_label = NULL;
static lv_obj_t *end_label = NULL;
static lv_obj_t *sensor_left = NULL;
static lv_obj_t *sensor_right = NULL;
static lv_obj_t *vorlaeufig = NULL;
static lv_obj_t *competitor_info = NULL;
static lv_obj_t *competitor_name = NULL;
static lv_obj_t *competitor_dog = NULL;

/* Font and image declarations */
LV_FONT_DECLARE(monospace);
LV_IMG_DECLARE(fist);
LV_IMG_DECLARE(hand);

/* Small alpha masks avoid relying on unsupported person/dog font glyphs. */
static const uint8_t person_icon_map[] = {
    0x00, 0x00, 0x07, 0xe0, 0x0f, 0xf0, 0x0f, 0xf0,
    0x0f, 0xf0, 0x0f, 0xf0, 0x07, 0xe0, 0x00, 0x00,
    0x03, 0xc0, 0x0f, 0xf0, 0x1f, 0xf8, 0x3f, 0xfc,
    0x3f, 0xfc, 0x3f, 0xfc, 0x1f, 0xf8, 0x00, 0x00,
};
static const uint8_t dog_icon_map[] = {
    0x00, 0x00, 0x00, 0x20, 0x00, 0x60, 0x00, 0xf8,
    0x00, 0xfe, 0x40, 0xfe, 0x60, 0xf0, 0x3f, 0xf0,
    0x1f, 0xf0, 0x1f, 0xf0, 0x1f, 0xf0, 0x1f, 0xe0,
    0x18, 0x60, 0x18, 0x60, 0x18, 0x60, 0x00, 0x00,
};
static const lv_img_dsc_t person_icon = {
    .header.cf = LV_IMG_CF_ALPHA_1BIT,
    .header.w = 16,
    .header.h = 16,
    .data_size = sizeof(person_icon_map),
    .data = person_icon_map,
};
static const lv_img_dsc_t dog_icon = {
    .header.cf = LV_IMG_CF_ALPHA_1BIT,
    .header.w = 16,
    .header.h = 16,
    .data_size = sizeof(dog_icon_map),
    .data = dog_icon_map,
};

HistoryEntry history[4];
int history_index = 0;
bool isDis = false;
static bool dis_preview_active = false;
static bool dis_preview_previous_state = false;
static bool g_ota_ui_override_active = false;
static int64_t last_displayed_time_ms = 0;
extern bool sensors_active;

extern char *pc_programm;
extern int controller_id;
extern int start_id;
extern int stop_id;

static int64_t display_time_ms(int64_t time_ms)
{
    if (time_ms < 0)
    {
        return 0;
    }

    return time_ms - (time_ms % 10);
}

static int64_t displayed_time_text_to_ms(const char *time_text)
{
    if (time_text == NULL)
    {
        return 0;
    }

    int64_t seconds = 0;
    int64_t hundredths = 0;
    int decimal_digits = 0;
    bool after_decimal_separator = false;

    for (const char *c = time_text; *c != '\0'; c++)
    {
        if (*c >= '0' && *c <= '9')
        {
            if (!after_decimal_separator)
            {
                if (seconds > (INT64_MAX / 1000 - (*c - '0')) / 10)
                {
                    return INT64_MAX;
                }
                seconds = seconds * 10 + (*c - '0');
            }
            else if (decimal_digits < 2)
            {
                hundredths = hundredths * 10 + (*c - '0');
                decimal_digits++;
            }
        }
        else if (*c == '.' || *c == ',')
        {
            after_decimal_separator = true;
        }
    }

    while (decimal_digits < 2)
    {
        hundredths *= 10;
        decimal_digits++;
    }

    if (seconds > (INT64_MAX - hundredths * 10) / 1000)
    {
        return INT64_MAX;
    }
    return seconds * 1000 + hundredths * 10;
}

static int64_t displayed_top_label_time_ms(void)
{
    int64_t displayed_time_ms = 0;

    lvgl_port_lock(-1);
    char *time_text = lv_label_get_text(top_label);
    displayed_time_ms = displayed_time_text_to_ms(time_text);
    lvgl_port_unlock();

    return displayed_time_ms;
}

static void setup_parcours_intro_screen(void)
{
    if (parcours_intro_screen != NULL)
    {
        return;
    }

    parcours_intro_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(parcours_intro_screen, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(parcours_intro_screen, LV_OPA_COVER, 0);

    parcours_intro_label = lv_label_create(parcours_intro_screen);
    lv_label_set_text(parcours_intro_label, "Parcoursbegehung\njetzt!");
    lv_obj_set_style_text_align(parcours_intro_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(parcours_intro_label, &lv_font_montserrat_38, 0);
    lv_obj_set_style_text_color(parcours_intro_label, lv_color_hex(0x1064ff), 0);
    lv_obj_align(parcours_intro_label, LV_ALIGN_CENTER, 0, -24);

    lv_obj_t *progress_bg = lv_obj_create(parcours_intro_screen);
    lv_obj_set_size(progress_bg, 360, 14);
    lv_obj_align(progress_bg, LV_ALIGN_CENTER, 0, 78);
    lv_obj_set_style_radius(progress_bg, 7, 0);
    lv_obj_set_style_bg_color(progress_bg, lv_color_hex(0xd9ebff), 0);
    lv_obj_set_style_bg_opa(progress_bg, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(progress_bg, 0, 0);
    lv_obj_set_style_pad_all(progress_bg, 0, 0);

    parcours_progress_fill = lv_obj_create(progress_bg);
    lv_obj_set_size(parcours_progress_fill, 0, 14);
    lv_obj_align(parcours_progress_fill, LV_ALIGN_LEFT_MID, 0, 0);
    lv_obj_set_style_radius(parcours_progress_fill, 7, 0);
    lv_obj_set_style_bg_color(parcours_progress_fill, lv_color_hex(0x1064ff), 0);
    lv_obj_set_style_bg_opa(parcours_progress_fill, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(parcours_progress_fill, 0, 0);

}

static void render_countdown_intro_frame(int elapsed_ms, int duration_ms, bool helper_pause)
{
    if (duration_ms <= 0)
    {
        duration_ms = 1;
    }

    const int progress_width = (360 * elapsed_ms) / duration_ms;

    lvgl_port_lock(-1);
    setup_parcours_intro_screen();
    const char *text = helper_pause ? "Helferpause" : "Parcoursbegehung\njetzt!";
    if (strcmp(lv_label_get_text(parcours_intro_label), text) != 0)
    {
        const lv_color_t color = lv_color_hex(helper_pause ? TIMEPANEL_HELPER_PAUSE_COLOR : 0x1064ff);
        lv_label_set_text_static(parcours_intro_label, text);
        lv_obj_set_style_text_color(parcours_intro_label, color, 0);
        lv_obj_set_style_bg_color(parcours_progress_fill, color, 0);
    }
    if (lv_scr_act() != parcours_intro_screen)
    {
        lv_scr_load(parcours_intro_screen);
    }
    lv_obj_set_width(parcours_progress_fill, progress_width > 360 ? 360 : progress_width);
    lv_refr_now(NULL);
    lvgl_port_unlock();
}

static void show_timing_screen_now(void)
{
    lvgl_port_lock(-1);
    if (timing_screen != NULL && lv_scr_act() != timing_screen)
    {
        lv_scr_load(timing_screen);
    }
    lvgl_port_unlock();
}

static void display_competitor(const TimepanelCompetitorPayload *competitor)
{
    lvgl_port_lock(-1);
    lv_label_set_text_fmt(competitor_name, "%s%s%s",
                          competitor->first_name,
                          competitor->first_name[0] && competitor->last_name[0] ? " " : "",
                          competitor->last_name);
    lv_label_set_text(competitor_dog, competitor->dog_name);
    if (competitor->first_name[0] || competitor->last_name[0] || competitor->dog_name[0])
    {
        lv_obj_clear_flag(competitor_info, LV_OBJ_FLAG_HIDDEN);
    }
    else
    {
        lv_obj_add_flag(competitor_info, LV_OBJ_FLAG_HIDDEN);
    }
    lvgl_port_unlock();
}

static bool handle_countdown_intro_message(const SevenSegmentDisplay *message,
                                           SevenSegmentDisplay *countdown)
{
    switch (message->type)
    {
    case SEVEN_SEGMENT_COUNTDOWN_RESET:
        show_timing_screen_now();
        setMilliseconds(0);
        return false;
    case SEVEN_SEGMENT_COUNTDOWN:
        if (message->time > 0)
        {
            *countdown = *message;
        }
        return true;
    case SEVEN_SEGMENT_SENSOR_STATUS:
        lvgl_port_lock(-1);
        draw_sensor_status_single(message->sensorStatus.sensor,
                                  message->sensorStatus.status,
                                  message->sensorStatus.num_sensors,
                                  message->sensorStatus.is_trigger);
        free(message->sensorStatus.status);
        lvgl_port_unlock();
        return true;
    case SEVEN_SEGMENT_NETWORK_FAULT:
        displayFault(message->startFault, message->stopFault);
        return true;
    case SEVEN_SEGMENT_COMPETITOR:
        display_competitor(&message->competitor);
        return true;
    default:
        return true;
    }
}

static bool run_countdown_intro(SevenSegmentDisplay *countdown)
{
    static const int INTRO_MS = 5000;
    const int intro_started_ms = (int)pdTICKS_TO_MS(xTaskGetTickCount());

    while ((int)pdTICKS_TO_MS(xTaskGetTickCount()) - intro_started_ms < INTRO_MS)
    {
        const int elapsed_ms =
            (int)pdTICKS_TO_MS(xTaskGetTickCount()) - intro_started_ms;
        render_countdown_intro_frame(elapsed_ms, INTRO_MS, countdown->helper_pause);

        SevenSegmentDisplay queued;
        if (xQueueReceive(sevenSegmentQueue, &queued, pdMS_TO_TICKS(50)))
        {
            if (!handle_countdown_intro_message(&queued, countdown))
            {
                return false;
            }
        }
    }

    show_timing_screen_now();
    return true;
}

void Seven_Segment_Task(void *params)
{
    setupSevenSegment();

    bool networkFault = false;

    while (true)
    {
        SevenSegmentDisplay toDisplay;
        if (xQueueReceive(sevenSegmentQueue, &toDisplay, portMAX_DELAY))
        {
            if (g_ota_ui_override_active && toDisplay.type != SEVEN_SEGMENT_OTA_STATUS)
            {
                if (toDisplay.type == SEVEN_SEGMENT_SENSOR_STATUS)
                {
                    free(toDisplay.sensorStatus.status);
                }
                continue;
            }

            switch (toDisplay.type)
            {
            case SEVEN_SEGMENT_NETWORK_FAULT:
                displayFault(toDisplay.startFault, toDisplay.stopFault);
                break;

            case SEVEN_SEGMENT_COUNTDOWN:
                handleCountdown(toDisplay);
                break;

            case SEVEN_SEGMENT_COUNTDOWN_RESET:
                break;

            case SEVEN_SEGMENT_COMPETITOR:
                display_competitor(&toDisplay.competitor);
                break;

            case SEVEN_SEGMENT_SET_TIME:
                setMilliseconds(toDisplay.time);
                break;

            case SEVEN_SEGMENT_STORE_TO_HISTORY:
                // Implement storing to history
                toDisplay.time = display_time_ms(toDisplay.time);
                setMilliseconds(toDisplay.time);
                add_to_history();
                remove_vorlaeufig();

                if (IS_THS_MODE)
                {
                    sendKey(HID_KEY_S);
                }
                break;
            case SEVEN_SEGMENT_TEMP_TIME:
                // Implement temporary time display
                toDisplay.time = display_time_ms(toDisplay.time);
                setMilliseconds(toDisplay.time);
                if (!isDis)
                {
                    timepanel_send_stop(displayed_top_label_time_ms());
                }
                add_vorlaeufig();
                break;
            case SEVEN_SEGMENT_SENSOR_STATUS:
                lvgl_port_lock(-1);
                draw_sensor_status_single(toDisplay.sensorStatus.sensor, toDisplay.sensorStatus.status, toDisplay.sensorStatus.num_sensors, toDisplay.sensorStatus.is_trigger);
                free(toDisplay.sensorStatus.status);
                lvgl_port_unlock();
                break;
            case SEVEN_SEGMENT_INCREASE_FAULT:
                inrease_fault();
                break;
            case SEVEN_SEGMENT_INCREASE_REFUSAL:
                increase_refusals();
                break;
            case SEVEN_SEGMENT_RESET_FAULT_REFUSAL:
                lvgl_port_lock(-1);
                remove_vorlaeufig();
                dis_preview_active = false;
                if (faults && refusals)
                {
                    lv_label_set_text(faults, "0");
                    lv_label_set_text(refusals, "0");
                    isDis = false;
                    setMilliseconds(0);
                }
                else
                {
                    ESP_LOGE(SEVEN_SEGMENT_TAG, "Labels not found");
                }
                lvgl_port_unlock();
                break;
            case SEVEN_SEGMENT_DIS:
                lvgl_port_lock(-1);
                if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
                {
                    isDis = !isDis;
                }
                else
                {
                    isDis = true;
                }
                lv_label_set_text(top_label, "DIS");
                lv_obj_set_style_text_color(top_label, lv_color_hex(0xFF0000), 0);
                lvgl_port_unlock();
                break;
            case SEVEN_SEGMENT_DIS_PREVIEW:
                lvgl_port_lock(-1);
                if (!dis_preview_active)
                {
                    dis_preview_previous_state = isDis;
                    dis_preview_active = true;
                }
                if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
                {
                    isDis = !dis_preview_previous_state;
                }
                else
                {
                    isDis = true;
                }
                lv_label_set_text(top_label, "DIS");
                lv_obj_set_style_text_color(top_label, lv_color_hex(0xFF0000), 0);
                lvgl_port_unlock();
                break;
            case SEVEN_SEGMENT_DIS_PREVIEW_REVERT:
                if (dis_preview_active)
                {
                    isDis = dis_preview_previous_state;
                    dis_preview_active = false;
                    setMilliseconds(last_displayed_time_ms);
                }
                break;
            case SEVEN_SEGMENT_DIS_PREVIEW_CONFIRM:
                dis_preview_active = false;
                break;
            default:
                ESP_LOGW(SEVEN_SEGMENT_TAG, "Unknown display type");
                break;
            }
        }
    }
}

void add_vorlaeufig()
{
    lvgl_port_lock(-1);
    if (!vorlaeufig)
    {
        vorlaeufig = lv_label_create(timing_screen);
        lv_label_set_text(vorlaeufig, "Verifizierung\nausstehend");
        lv_obj_set_style_text_font(vorlaeufig, &lv_font_montserrat_26, 0);
        lv_obj_set_style_text_color(vorlaeufig, lv_color_hex(0xFF0000), 0);
        lv_obj_align(vorlaeufig, LV_ALIGN_TOP_MID, 0, 10);
        lv_obj_set_style_text_color(top_label, lv_color_hex(0xFF0000), 0);
    }
    lvgl_port_unlock();
}

void remove_vorlaeufig()
{
    lvgl_port_lock(-1);
    if (vorlaeufig)
    {
        lv_obj_del(vorlaeufig);
        vorlaeufig = NULL;
        lv_obj_set_style_text_color(top_label, lv_color_hex(0x000000), 0);
    }
    lvgl_port_unlock();
}

void increase_refusals()
{
    lvgl_port_lock(-1);
    if (refusals)
    {
        char *text = lv_label_get_text(refusals);
        ESP_LOGI(SEVEN_SEGMENT_TAG, "Current refusals: %s", text);
        int refusal_count = atoi(text);
        refusal_count++;
        // figure out string length
        int length = snprintf(NULL, 0, "%d", refusal_count);
        char *new_text = malloc(length + 1);
        if (!new_text)
        {
            ESP_LOGE(SEVEN_SEGMENT_TAG, "Failed to allocate memory for new_text");
            lvgl_port_unlock();
            return;
        }
        snprintf(new_text, length + 1, "%d", refusal_count);
        ESP_LOGI(SEVEN_SEGMENT_TAG, "New refusals: %s", new_text);
        lv_label_set_text(refusals, new_text);
        free(new_text);
    }
    else
    {
        ESP_LOGE(SEVEN_SEGMENT_TAG, "Refusals label not found");
    }
    lvgl_port_unlock();
}

void inrease_fault()
{
    lvgl_port_lock(-1);
    if (faults)
    {
        char *text = lv_label_get_text(faults);
        ESP_LOGI(SEVEN_SEGMENT_TAG, "Current faults: %s", text);
        int fault_count = atoi(text);
        fault_count++;
        // figure out string length
        int length = snprintf(NULL, 0, "%d", fault_count);
        char *new_text = malloc(length + 1);
        if (!new_text)
        {
            ESP_LOGE(SEVEN_SEGMENT_TAG, "Failed to allocate memory for new_text");
            lvgl_port_unlock();
            return;
        }
        snprintf(new_text, length + 1, "%d", fault_count);
        ESP_LOGI(SEVEN_SEGMENT_TAG, "New faults: %s", new_text);
        lv_label_set_text(faults, new_text);
        free(new_text);
    }
    else
    {
        ESP_LOGE(SEVEN_SEGMENT_TAG, "Faults label not found");
    }
    lvgl_port_unlock();
}

esp_err_t app_lcd_init(void)
{
    if (lcd_panel != NULL && lcd_io != NULL)
    {
        return ESP_OK;
    }

    esp_err_t ret = ESP_OK;

    // Configure LCD backlight GPIO
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << LCD_GPIO_BL};
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));

    // Initialize SPI bus
    ESP_LOGD(SEVEN_SEGMENT_TAG, "Initialize SPI bus");
    spi_bus_config_t buscfg = {
        .sclk_io_num = LCD_GPIO_SCLK,
        .mosi_io_num = LCD_GPIO_MOSI,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = LCD_H_RES * LCD_DRAW_BUFF_HEIGHT * sizeof(uint16_t)};
    ESP_RETURN_ON_ERROR(spi_bus_initialize(LCD_SPI_HOST, &buscfg, SPI_DMA_CH_AUTO), SEVEN_SEGMENT_TAG, "SPI init failed");

    // Install panel IO
    ESP_LOGD(SEVEN_SEGMENT_TAG, "Install panel IO");
    esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = LCD_GPIO_DC,
        .cs_gpio_num = LCD_GPIO_CS,
        .pclk_hz = LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = LCD_CMD_BITS,
        .lcd_param_bits = LCD_PARAM_BITS,
        .spi_mode = 0,
        .trans_queue_depth = 10};
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)LCD_SPI_HOST, &io_config, &lcd_io), err, SEVEN_SEGMENT_TAG, "New panel IO failed");

    // Install LCD driver
    ESP_LOGD(SEVEN_SEGMENT_TAG, "Install LCD driver");
    esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = LCD_GPIO_RST,
        .color_space = LCD_COLOR_SPACE,
        .bits_per_pixel = LCD_BITS_PER_PIXEL};
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_st7789(lcd_io, &panel_config, &lcd_panel), err, SEVEN_SEGMENT_TAG, "New panel failed");

    // Initialize LCD panel
    esp_lcd_panel_reset(lcd_panel);
    esp_lcd_panel_init(lcd_panel);
    esp_lcd_panel_mirror(lcd_panel, true, true);
    esp_lcd_panel_disp_on_off(lcd_panel, true);

    // Turn on LCD backlight
    ESP_ERROR_CHECK(gpio_set_level(LCD_GPIO_BL, LCD_BL_ON_LEVEL));

    esp_lcd_panel_set_gap(lcd_panel, 0, 0);
    esp_lcd_panel_invert_color(lcd_panel, false);

    return ret;

err:
    cleanup_lcd_resources();
    return ret;
}

void lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data)
{
    esp_lcd_touch_handle_t touch = (esp_lcd_touch_handle_t)drv->user_data;
    assert(touch);

    uint16_t tp_x, tp_y;
    uint8_t tp_cnt = 0;

    // Read touch data
    esp_lcd_touch_read_data(touch);
    bool tp_pressed = esp_lcd_touch_get_coordinates(touch, &tp_x, &tp_y, NULL, &tp_cnt, 1);

    if (tp_pressed && tp_cnt > 0)
    {
        data->point.x = tp_x;
        data->point.y = tp_y;
        data->state = LV_INDEV_STATE_PRESSED;
        ESP_LOGD(SEVEN_SEGMENT_TAG, "Touch position: %d,%d", tp_x, tp_y);
    }
    else
    {
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

esp_err_t app_lvgl_init(void)
{
    if (lvgl_disp != NULL)
    {
        return ESP_OK;
    }
    if (lcd_io == NULL || lcd_panel == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    // Initialize LVGL
    lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,
        .task_stack = 16096,
        .task_affinity = -1,
        .task_max_sleep_ms = 8,
        .timer_period_ms = 1};
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), SEVEN_SEGMENT_TAG, "LVGL port initialization failed");

    // Add LCD screen
    ESP_LOGD(SEVEN_SEGMENT_TAG, "Add LCD screen");
    lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_io,
        .panel_handle = lcd_panel,
        // The port expects pixels and multiplies by sizeof(lv_color_t) itself.
        .buffer_size = LCD_H_RES * LCD_DRAW_BUFF_HEIGHT,
        .double_buffer = LCD_DRAW_BUFF_DOUBLE,
        .hres = LCD_H_RES,
        .vres = LCD_V_RES,
        .monochrome = false,
        .rotation = {
            .swap_xy = true,
            .mirror_x = false,
            .mirror_y = false},
        .flags = {.buff_dma = true}};
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);

    return lvgl_disp != NULL ? ESP_OK : ESP_ERR_NO_MEM;
}

static void show_firmware_status_screen(const char *text)
{
    g_ota_ui_override_active = true;
    if (app_lcd_init() != ESP_OK || app_lvgl_init() != ESP_OK)
    {
        ESP_LOGE(SEVEN_SEGMENT_TAG, "Unable to initialize firmware status display");
        return;
    }

    lvgl_port_lock(-1);
    lv_obj_t *screen = lv_scr_act();
    lv_obj_clean(screen);
    lv_obj_set_style_bg_color(screen, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    lv_obj_t *label = lv_label_create(screen);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_38, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0x000000), 0);
    lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
    lv_refr_now(NULL);
    lvgl_port_unlock();
}

void show_firmware_check_screen(void)
{
    show_firmware_status_screen("Checking Firmware");
}

void show_firmware_upgrade_screen(const dogdog_ota_progress_t *progress)
{
    char text[128];
    if (progress != NULL) {
        if (progress->total_size > 0 && progress->progress_percent >= 0) {
            const double received_mb = (double)progress->bytes_received / (1024.0 * 1024.0);
            const double total_mb = (double)progress->total_size / (1024.0 * 1024.0);
            snprintf(text,
                     sizeof(text),
                     "Firmware Upgrade %d%%\n%.1f/%.1f MB",
                     progress->progress_percent,
                     received_mb,
                     total_mb);
        } else if (progress->bytes_received >= 0) {
            const double received_mb = (double)progress->bytes_received / (1024.0 * 1024.0);
            snprintf(text,
                     sizeof(text),
                     "Firmware Upgrade\n%.1f MB",
                     received_mb);
        } else {
            snprintf(text, sizeof(text), "Firmware Upgrade");
        }
    } else {
        snprintf(text, sizeof(text), "Firmware Upgrade");
    }
    show_firmware_status_screen(text);
}

void setupSevenSegment()
{
    /* LCD HW initialization */
    ESP_ERROR_CHECK(app_lcd_init());

    ESP_LOGI(SEVEN_SEGMENT_TAG, "Initialize touch controller");
    // esp_lcd_touch_new_i2c_cst816s(tp_io_handle, &tp_cfg, &touch);

    /* LVGL initialization */
    ESP_ERROR_CHECK(app_lvgl_init());

    lvgl_port_lock(-1);
    setup_splashscreen();
    setup_timing_screen();
    setup_pc_programm_screen();

    xTaskNotifyGive(buttonTask);

    lv_scr_load_anim(pc_programm_screen, LV_SCR_LOAD_ANIM_MOVE_TOP, 500, 0, false);
    lvgl_port_unlock();

    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    xTaskNotifyGive(buttonTask);
    lvgl_port_lock(-1);
    // Buzz for startup
    xQueueSend(buzzerQueue, &(int){BUZZER_STARTUP}, 0);

    lv_scr_load_anim(timing_screen, LV_SCR_LOAD_ANIM_MOVE_TOP, 500, 0, false);
    // Firmware checks are complete; accept normal timing and penalty updates.
    g_ota_ui_override_active = false;
    lvgl_port_unlock();
}

void setup_splashscreen()
{
    splash_screen = lv_scr_act();
    lv_obj_clean(splash_screen);
    lv_obj_set_style_bg_color(splash_screen, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(splash_screen, LV_OPA_COVER, 0);

    LV_IMG_DECLARE(Logo_Black);
    avatar = lv_img_create(splash_screen);
    lv_img_set_src(avatar, &Logo_Black);

    lv_obj_align(avatar, LV_ALIGN_CENTER, 0, 0);

    char id_text[48];
    snprintf(id_text, sizeof(id_text), "Station:%d Start:%d Stop:%d", controller_id, start_id, stop_id);
    lv_obj_t *id_label = lv_label_create(splash_screen);
    lv_label_set_text(id_label, id_text);
    lv_obj_set_style_text_font(id_label, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(id_label, lv_color_hex(0x666666), 0);
    lv_obj_align(id_label, LV_ALIGN_BOTTOM_LEFT, 8, -6);

    lvgl_port_unlock();
    vTaskDelay(pdMS_TO_TICKS(5000));
    lvgl_port_lock(-1);
}

void setup_timing_screen()
{
    timing_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(timing_screen, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(timing_screen, LV_OPA_COVER, 0);

    draw_vertical_line(115);
    draw_vertical_line(480 - 115);

    // on the left side of the line print Sensoren
    lv_obj_t *label = lv_label_create(timing_screen);
    lv_label_set_text(label, "Sensoren");
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, 20, 5);

    lv_obj_t *history_label = lv_label_create(timing_screen);
    lv_label_set_text(history_label, "History");
    lv_obj_align(history_label, LV_ALIGN_TOP_RIGHT, -35, 5);

    top_label = lv_label_create(timing_screen);
    lv_obj_set_style_text_align(top_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(top_label, &monospace, 0);
    lv_obj_align(top_label, LV_ALIGN_CENTER, 0, -55);
    lv_obj_set_style_text_color(top_label, lv_color_hex(0x000000), 0);
    lv_label_set_text(top_label, "0.00");

    hand_image = lv_img_create(timing_screen);
    lv_img_set_src(hand_image, &hand);
    // position left under top label
    lv_obj_align(hand_image, LV_ALIGN_CENTER, -30, 25);

    fist_image = lv_img_create(timing_screen);
    lv_img_set_src(fist_image, &fist);
    // position right under top label
    lv_obj_align(fist_image, LV_ALIGN_CENTER, 70, 25);

    refusals = lv_label_create(timing_screen);
    lv_obj_set_style_text_font(refusals, &lv_font_montserrat_44, 0);
    lv_obj_align(refusals, LV_ALIGN_CENTER, 30, 25);
    lv_obj_set_style_text_color(refusals, lv_color_hex(0x000000), 0);
    // set to 0
    lv_label_set_text(refusals, "0");

    faults = lv_label_create(timing_screen);
    lv_obj_set_style_text_font(faults, &lv_font_montserrat_44, 0);
    lv_obj_align(faults, LV_ALIGN_CENTER, -70, 25);
    lv_obj_set_style_text_color(faults, lv_color_hex(0x000000), 0);
    // set to 0
    lv_label_set_text(faults, "0");

    // Keep competitor details in the lower part of the central timing column.
    competitor_info = lv_obj_create(timing_screen);
    lv_obj_remove_style_all(competitor_info);
    lv_obj_set_size(competitor_info, 230, 44);
    lv_obj_align(competitor_info, LV_ALIGN_BOTTOM_MID, 0, -20);
    lv_obj_clear_flag(competitor_info, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_font(competitor_info, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(competitor_info, lv_color_hex(0x000000), 0);
    lv_obj_set_style_text_align(competitor_info, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_add_flag(competitor_info, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *person_image = lv_img_create(competitor_info);
    lv_img_set_src(person_image, &person_icon);
    lv_obj_set_pos(person_image, 0, 2);

    competitor_name = lv_label_create(competitor_info);
    lv_label_set_text(competitor_name, "");
    lv_label_set_long_mode(competitor_name, LV_LABEL_LONG_DOT);
    lv_obj_set_size(competitor_name, 206, 20);
    lv_obj_set_pos(competitor_name, 24, 0);

    lv_obj_t *dog_image = lv_img_create(competitor_info);
    lv_img_set_src(dog_image, &dog_icon);
    lv_obj_set_pos(dog_image, 0, 26);

    competitor_dog = lv_label_create(competitor_info);
    lv_label_set_text(competitor_dog, "");
    lv_label_set_long_mode(competitor_dog, LV_LABEL_LONG_DOT);
    lv_obj_set_size(competitor_dog, 206, 20);
    lv_obj_set_pos(competitor_dog, 24, 24);

    // add_reset_button();

    const int NUM_SENSORS_LEFT = 10, NUM_SENSORS_RIGHT = 10;
    bool sensor_connected_left[10] = {0};
    bool sensor_connected_right[10] = {0};

    draw_sensor_status(sensor_connected_left, sensor_connected_right, NUM_SENSORS_LEFT, NUM_SENSORS_RIGHT);
    draw_connection_status(2, 2);
}

void setup_pc_programm_screen()
{
    pc_programm_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(pc_programm_screen, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(pc_programm_screen, LV_OPA_COVER, 0);
    draw_vertical_line(115);
    draw_vertical_line(480 - 115);

    lv_obj_t *title_label = lv_label_create(pc_programm_screen);
    lv_label_set_text(title_label, "Welcher \nAuswertungsmodus?");
    // make the text center aligned
    lv_obj_set_style_text_align(title_label, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(title_label, &lv_font_montserrat_30, 0);
    lv_obj_align(title_label, LV_ALIGN_TOP_MID, 10, 10);

    // Create two boxes a green and blue one with text Webmelden and Simple Agility
    lv_obj_t *webmelden_box = lv_obj_create(pc_programm_screen);
    lv_obj_set_style_bg_color(webmelden_box, lv_color_hex(0x00FF00), 0);
    lv_obj_set_size(webmelden_box, 150, 100);
    lv_obj_align(webmelden_box, LV_ALIGN_LEFT_MID, 20, 0);
    lv_obj_t *webmelden_label = lv_label_create(webmelden_box);
    lv_label_set_text(webmelden_label, "Webmelden");
    lv_obj_set_style_text_font(webmelden_label, &lv_font_montserrat_16, 0);
    lv_obj_align(webmelden_label, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *simple_agility_box = lv_obj_create(pc_programm_screen);
    lv_obj_set_style_bg_color(simple_agility_box, lv_color_hex(0x0000FF), 0);
    lv_obj_set_size(simple_agility_box, 100, 100);
    lv_obj_align(simple_agility_box, LV_ALIGN_LEFT_MID, 190, 0);
    lv_obj_t *simple_agility_label = lv_label_create(simple_agility_box);
    lv_label_set_text(simple_agility_label, "Simple\nAgility");
    lv_obj_set_style_text_font(simple_agility_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(simple_agility_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(simple_agility_label, LV_ALIGN_CENTER, 0, 0);

    lv_obj_t *ths_box = lv_obj_create(pc_programm_screen);
    lv_obj_set_style_bg_color(ths_box, lv_color_hex(0xFFFF00), 0);
    lv_obj_set_size(ths_box, 100, 100);
    lv_obj_align(ths_box, LV_ALIGN_LEFT_MID, 310, 0);
    lv_obj_t *ths_label = lv_label_create(ths_box);
    lv_label_set_text(ths_label, "THS");
    lv_obj_set_style_text_font(ths_label, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(ths_label, lv_color_hex(0x000000), 0);
    lv_obj_align(ths_label, LV_ALIGN_CENTER, 0, 0);
}

void setMilliseconds(int64_t timeToSet)
{
    timeToSet = display_time_ms(timeToSet);
    last_displayed_time_ms = timeToSet;
    char numberString[32];

    // Always show two decimals, regardless of value
    snprintf(numberString, sizeof(numberString), "%" PRId64 ".%02" PRId64,
             timeToSet / 1000, (timeToSet % 1000) / 10);

    // TODO: Show milliseconds
    lvgl_port_lock(-1);
    if (isDis)
    {
        lv_label_set_text(top_label, "DIS");
        lv_obj_set_style_text_color(top_label, lv_color_hex(0xFF0000), 0);
    }
    else
    {
        lv_label_set_text(top_label, numberString);
        lv_obj_set_style_text_color(top_label, lv_color_hex(0x000000), 0);
    }
    lvgl_port_unlock();
}

void setSeconds(int64_t timeToSet)
{
    if (timeToSet < 0)
    {
        timeToSet = 0;
    }
    char numberString[32];
    snprintf(numberString, sizeof(numberString), "%02" PRId64 ":%02" PRId64,
             timeToSet / 60, timeToSet % 60);

    lvgl_port_lock(-1);
    // add_reset_button();

    lv_obj_align(top_label, LV_ALIGN_CENTER, 0, -50);
    lv_obj_set_style_text_color(top_label, lv_color_hex(0x00FF00), 0);
    lv_label_set_text(top_label, numberString);
    lvgl_port_unlock();
}

static void print_serial_finish_time(void)
{
    printf("e%05" PRId64 ".%02" PRId64 "\n",
           last_displayed_time_ms / 1000, (last_displayed_time_ms % 1000) / 10);
}

void add_to_history()
{
    lvgl_port_lock(-1);
    // get time text from top label
    char *time_text = lv_label_get_text(top_label);
    int64_t timepanel_time_ms = displayed_time_text_to_ms(time_text);
    bool send_timepanel_stop = !isDis;
    bool send_keyboard_time = false;
    char keyboard_time_text[32];
    // get faults and refusal from their labels
    char *fault_text = lv_label_get_text(faults);
    char *refusal_text = lv_label_get_text(refusals);

    ESP_LOGI(SEVEN_SEGMENT_TAG, "History Entry - Time: %s, Fault: %s, Refusal: %s", time_text, fault_text, refusal_text);

    if (sensors_active)
    {
        if (IS_SIMPLE_AGILITY_MODE)
        {
            if (!isDis)
            {
                // not dis
                // the programm is simple-agility
                // output the message: 'e00024,65\n' (the time 24,65s padded to 5 digits with leading zeros)
                // time text is the time in seconds with 2 decimals and comma as decimal separator
                print_serial_finish_time();
            }
            else
            {
                // dis
                // send e00000,00
                printf("e00000,00\n");
            }
        }
        else if (strcmp(pc_programm, "webmelden") == 0)
        {
            // Snapshot LVGL's text before releasing its lock for USB waits.
            snprintf(keyboard_time_text, sizeof(keyboard_time_text), "%s", isDis ? "" : time_text);
            send_keyboard_time = true;
        }
    }
    else if (IS_THS_MODE)
    {
        if (!isDis)
        {
            // not dis
            // the programm is simple-agility
            // output the message: 'e00024,65\n' (the time 24,65s padded to 5 digits with leading zeros)
            // time text is the time in seconds with 2 decimals and comma as decimal separator
            print_serial_finish_time();
        }
        else
        {
            // dis
            // send e00000,00
            printf("e00000,00\n");
        }
    }

    // Add entry to history
    HistoryEntry entry;
    entry.box = lv_obj_create(timing_screen);
    entry.time = lv_label_create(entry.box);
    entry.fault = lv_label_create(entry.box);
    entry.refusal = lv_label_create(entry.box);
    entry.fault_image = lv_img_create(entry.box);
    entry.refusal_image = lv_img_create(entry.box);

    lv_img_set_src(entry.fault_image, &hand);
    lv_img_set_src(entry.refusal_image, &fist);
    lv_label_set_text(entry.time, time_text);
    lv_label_set_text(entry.fault, fault_text);
    lv_label_set_text(entry.refusal, refusal_text);

    if (history_index >= 4)
    {
        // delete oldest entry
        lv_obj_del(history[3].box);
    }
    else
    {
        history_index++;
    }

    for (int i = 3; i > 0; i--)
    {
        history[i] = history[i - 1];
    }

    history[0] = entry;

    for (int i = 0; i < history_index; i++)
    {
        draw_history_element(&history[i], i);
    }

    lvgl_port_unlock();

    if (send_keyboard_time)
    {
        // Keep the complete entry together and stop after an unconfirmed report.
        sendTextWithKeys(HID_KEY_TAB, keyboard_time_text, HID_KEY_ENTER);
    }

    if (send_timepanel_stop)
    {
        timepanel_send_stop(timepanel_time_ms);
    }
}

void draw_history_element(HistoryEntry *entry, int index)
{
    // make box grey
    lv_obj_set_style_bg_color(entry->box, lv_color_hex(0xEEEEEE), 0);
    lv_obj_set_style_bg_opa(entry->box, LV_OPA_COVER, 0);
    lv_obj_set_size(entry->box, 105, 60);
    // set no padding
    lv_obj_set_style_pad_all(entry->box, 0, 0);
    lv_obj_align(entry->box, LV_ALIGN_TOP_RIGHT, -5, 35 + index * 65);

    // Draw the history entry at the specified index
    lv_obj_set_style_text_align(entry->time, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(entry->time, &lv_font_montserrat_16, 0);
    lv_obj_align(entry->time, LV_ALIGN_TOP_MID, 0, 3);

    lv_obj_set_style_text_align(entry->fault, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(entry->fault, &lv_font_montserrat_16, 0);
    lv_obj_align(entry->fault, LV_ALIGN_TOP_LEFT, 10, 28);

    lv_obj_align(entry->fault_image, LV_ALIGN_TOP_LEFT, 15, 15);
    lv_img_set_zoom(entry->fault_image, 128);

    lv_obj_set_style_text_align(entry->refusal, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_text_font(entry->refusal, &lv_font_montserrat_16, 0);
    lv_obj_align(entry->refusal, LV_ALIGN_TOP_LEFT, 55, 28);

    lv_obj_align(entry->refusal_image, LV_ALIGN_TOP_LEFT, 60, 15);
    lv_img_set_zoom(entry->refusal_image, 128);
}

void add_reset_button()
{
    lvgl_port_lock(-1);
    if (reset_button == NULL)
    {
        reset_button = lv_btn_create(timing_screen);
        lv_obj_set_size(reset_button, 200, 50);
        lv_obj_align(reset_button, LV_ALIGN_BOTTOM_MID, 0, -25);

        lv_obj_t *reset_label = lv_label_create(reset_button);
        lv_label_set_text(reset_label, "Reset");
        lv_obj_set_style_text_align(reset_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_style_text_color(reset_label, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_font(reset_label, &lv_font_montserrat_20, 0);

        // Add callback to reset button
        lv_obj_add_event_cb(reset_button, reset_btn_event_cb,
                            LV_EVENT_CLICKED, NULL);
    }
    lvgl_port_unlock();
}

void del_reset_button()
{
    lvgl_port_lock(-1);
    if (reset_button != NULL)
    {
        lv_obj_del(reset_button);
        reset_button = NULL;
    }
    lvgl_port_unlock();
}

void handleCountdown(SevenSegmentDisplay toDisplay)
{
    timepanel_set_parcours_timer_active(true);

    if (!run_countdown_intro(&toDisplay))
    {
        timepanel_set_parcours_timer_active(false);
        return;
    }

    int countdown_duration_ms = toDisplay.time;
    int startTime = (int)pdTICKS_TO_MS(xTaskGetTickCount());
    int endTime = startTime + countdown_duration_ms;
    int remainingTime = endTime - (int)pdTICKS_TO_MS(xTaskGetTickCount());

    setSeconds(remainingTime / 1000);
    xQueueSend(buzzerQueue, &(int){BUZZER_7_MINUTE_TIMER_START}, 0);

    while (remainingTime > 0)
    {
        setSeconds(remainingTime / 1000);
        remainingTime = endTime - (int)pdTICKS_TO_MS(xTaskGetTickCount());

        if (xQueueReceive(sevenSegmentQueue, &toDisplay, pdMS_TO_TICKS(200)))
        {
            if (toDisplay.type == SEVEN_SEGMENT_COUNTDOWN_RESET)
            {
                setMilliseconds(0);
                timepanel_set_parcours_timer_active(false);
                return;
            }
            else if (toDisplay.type == SEVEN_SEGMENT_COUNTDOWN)
            {
                countdown_duration_ms = toDisplay.time;
                startTime = (int)pdTICKS_TO_MS(xTaskGetTickCount());
                endTime = startTime + countdown_duration_ms;
                remainingTime = endTime - (int)pdTICKS_TO_MS(xTaskGetTickCount());
            }
            else if (toDisplay.type == SEVEN_SEGMENT_SENSOR_STATUS)
            {
                lvgl_port_lock(-1);
                draw_sensor_status_single(toDisplay.sensorStatus.sensor, toDisplay.sensorStatus.status, toDisplay.sensorStatus.num_sensors, toDisplay.sensorStatus.is_trigger);
                free(toDisplay.sensorStatus.status);
                lvgl_port_unlock();
            }
            else if (toDisplay.type == SEVEN_SEGMENT_NETWORK_FAULT)
            {
                displayFault(toDisplay.startFault, toDisplay.stopFault);
            }
            else if (toDisplay.type == SEVEN_SEGMENT_COMPETITOR)
            {
                display_competitor(&toDisplay.competitor);
            }
        }
    }

    finalizeCountdown();
    timepanel_set_parcours_timer_active(false);
}

void finalizeCountdown()
{
    for (int i = 0; i < 4; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(500));
        lvgl_port_lock(-1);
        lv_obj_set_style_text_color(top_label, lv_color_hex(0xFF0000), 0);
        lvgl_port_unlock();
        vTaskDelay(pdMS_TO_TICKS(500));
        setSeconds(0);
        xQueueSend(buzzerQueue, &(int){BUZZER_7_MINUTE_TIMER_END}, 0);
    }
    vTaskDelay(pdMS_TO_TICKS(2000));
}

void cleanup_lcd_resources()
{
    if (lcd_panel)
    {
        esp_lcd_panel_del(lcd_panel);
        lcd_panel = NULL;
    }
    if (lcd_io)
    {
        esp_lcd_panel_io_del(lcd_io);
        lcd_io = NULL;
    }
    spi_bus_free(LCD_SPI_HOST);
}

void draw_connection_status(int start_alive, int end_alive)
{
    if (start_label == NULL)
    {
        start_label = lv_label_create(timing_screen);
        lv_obj_align(start_label, LV_ALIGN_TOP_LEFT, 25, 33);
    }

    if (end_label == NULL)
    {
        end_label = lv_label_create(timing_screen);
        lv_obj_align(end_label, LV_ALIGN_TOP_LEFT, 70, 33);
    }

    if (start_alive == 2)
    {
        draw_sensor_status_single(SENSOR_START, NULL, -1, false);
    }
    if (end_alive == 2)
    {
        draw_sensor_status_single(SENSOR_STOP, NULL, -1, false);
    }

    lv_color_t start_color;
    lv_color_t end_color;

    if (start_alive == 0)
    {
        start_color = lv_color_hex(0x00FF00); // green
    }
    else if (start_alive == 1)
    {
        start_color = lv_color_hex(0xFFFF00); // orange
    }
    else if (start_alive == 2)
    {
        start_color = lv_color_hex(0xFF0000); // red
    }

    if (end_alive == 0)
    {
        end_color = lv_color_hex(0x00FF00); // green
    }
    else if (end_alive == 1)
    {
        end_color = lv_color_hex(0xFFFF00); // orange
    }
    else if (end_alive == 2)
    {
        end_color = lv_color_hex(0xFF0000); // red
    }

    lv_label_set_text(start_label, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_color(start_label, start_color, 0);

    lv_label_set_text(end_label, LV_SYMBOL_WIFI);
    lv_obj_set_style_text_color(end_label, end_color, 0);
}

void draw_sensor_status(bool *sensor_connected_left, bool *sensor_connected_right, int num_sensors_left, int num_sensors_right)
{
    draw_sensor_status_single(SENSOR_START, sensor_connected_left, num_sensors_left, false);
    draw_sensor_status_single(SENSOR_STOP, sensor_connected_right, num_sensors_right, false);
}

void draw_sensor_status_single(int sensor, bool *status, int num, bool is_trigger)
{
    if (num > 64 || (num > 0 && status == NULL))
    {
        ESP_LOGW(SEVEN_SEGMENT_TAG, "Ignoring invalid sensor display state");
        return;
    }
    lv_obj_t *sensor_box = NULL;
    if (sensor == SENSOR_START)
    {
        if (sensor_left != NULL)
        {
            lv_obj_del(sensor_left);
        }
        sensor_left = lv_obj_create(timing_screen);
        sensor_box = sensor_left;
        lv_obj_align(sensor_left, LV_ALIGN_TOP_LEFT, 22, 57);
        // set size
        lv_obj_set_size(sensor_left, 25, num * 25 + 5);
        lv_obj_set_style_pad_all(sensor_left, 0, 0);
    }
    else
    {
        if (sensor_right != NULL)
        {
            lv_obj_del(sensor_right);
        }
        sensor_right = lv_obj_create(timing_screen);
        sensor_box = sensor_right;
        lv_obj_align(sensor_right, LV_ALIGN_TOP_LEFT, 67, 57);
        // set size
        lv_obj_set_size(sensor_right, 25, num * 25 + 3);
        lv_obj_set_style_pad_all(sensor_right, 0, 0);
    }
    for (int i = 0; i < num; i++)
    {
        lv_obj_t *text = lv_label_create(sensor_box);
        if (status[i])
        {
            lv_label_set_text(text, LV_SYMBOL_OK);
            lv_obj_set_style_text_color(text, lv_color_hex(0x00FF00), 0); // green
        }
        else
        {

            if (is_trigger)
            {
                lv_label_set_text(text, LV_SYMBOL_SHUFFLE);
                lv_obj_set_style_text_color(text, lv_color_hex(0x00aaFF), 0); // light blue
            }
            else
            {
                lv_label_set_text(text, LV_SYMBOL_CLOSE);
                lv_obj_set_style_text_color(text, lv_color_hex(0xFF0000), 0); // red
            }
        }
        lv_obj_set_style_text_font(text, &lv_font_montserrat_20, 0);
        lv_obj_align(text, LV_ALIGN_TOP_MID, 0, i * 25);
    }
}

void draw_vertical_line(int x_pos)
{
    static lv_point_t line_points[2];
    line_points[0].x = 0;
    line_points[0].y = 4;
    line_points[1].x = 0;
    line_points[1].y = 315;

    lv_obj_t *line = lv_line_create(timing_screen);
    lv_line_set_points(line, line_points, 2);

    /* Style */
    lv_obj_set_style_line_color(line, lv_color_hex(0xb0b0b0), 0); // grey
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, false, 0);

    /* Position on screen */
    lv_obj_set_pos(line, x_pos, 0); // Screen coordinate (x_pos,0)
}

void draw_line(int x1, int y1, int x2, int y2)
{
    lv_point_t *line_points = malloc(sizeof(lv_point_t) * 2);
    if (line_points == NULL)
    {
        ESP_LOGE(SEVEN_SEGMENT_TAG, "Failed to allocate memory for line_points");
        return;
    }
    line_points[0].x = x1;
    line_points[0].y = y1;
    line_points[1].x = x2;
    line_points[1].y = y2;

    lv_obj_t *line = lv_line_create(timing_screen);
    lv_line_set_points(line, line_points, 2);

    /* Style */
    lv_obj_set_style_line_color(line, lv_color_hex(0xb0b0b0), 0); // grey
    lv_obj_set_style_line_width(line, 2, 0);
    lv_obj_set_style_line_rounded(line, false, 0);

    lv_obj_set_pos(line, 0, 0);
}

void reset_btn_event_cb(lv_event_t *e)
{
    int toSend = TIMER_RESET;
    xQueueSend(resetQueue, &toSend, 0);
}

void displayFault(int start, int stop)
{
    lvgl_port_lock(-1);
    draw_connection_status(start, stop);
    lvgl_port_unlock();
}
