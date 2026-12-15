#ifndef __SEGMENT_H
#define __SEGMENT_H
#include "esp_err.h"
#include "esp_log.h"
#include "esp_check.h"
#include "driver/i2c.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lvgl_port.h"
#include "lv_conf.h"
#include "esp_lcd_touch_cst816s.h"
#include <esp_system.h>
#include "soc/soc.h"
#include "LoraNetwork.h"
#include "OTA.h"
#include "TimepanelProtocol.h"

#define IS_THS_MODE (strcmp(pc_programm, "ths") == 0)
#define IS_SIMPLE_AGILITY_MODE (strcmp(pc_programm, "simple-agility") == 0)

typedef struct SevenSegmentDisplay
{
    int64_t time;
    int type;
    int startFault;            // 1 = Bad Signal; 2 = Fault
    int stopFault;             // 1 = Bad Signal; 2 = Fault
    SensorStatus sensorStatus; // Used for SEVEN_SEGMENT_SENSOR_STATUS
    int progress_percent;
    size_t bytes_received;
    size_t total_size;
    bool ota_ui_override;
    bool helper_pause;         // Used for SEVEN_SEGMENT_COUNTDOWN
    TimepanelCompetitorPayload competitor;
} SevenSegmentDisplay;

typedef struct HistoryEntry
{
    lv_obj_t *time;
    lv_obj_t *fault;
    lv_obj_t *fault_image;
    lv_obj_t *refusal;
    lv_obj_t *refusal_image;
    lv_obj_t *box;
} HistoryEntry;

void Seven_Segment_Task(void *params);

void increase_refusals();

void inrease_fault();

void setupSevenSegment();
void show_firmware_check_screen(void);
void show_firmware_upgrade_screen(const dogdog_ota_progress_t *progress);

void setup_timing_screen();
void setup_splashscreen();
void setup_pc_programm_screen();
void finalizeCountdown();
void cleanup_lcd_resources();
void handleCountdown(SevenSegmentDisplay toDisplay);
void draw_vertical_line(int x_pos);
void draw_sensor_status(bool *sensor_connected_left, bool *sensor_connected_right, int num_sensors_left, int num_sensors_right);
void draw_sensor_status_single(int sensor, bool *status, int num, bool is_trigger);
void draw_line(int x1, int y1, int x2, int y2);
void draw_connection_status(int start_alive, int end_alive);
void add_to_history();
void draw_history_element(HistoryEntry *entry, int index);
/* Adapt to LCD */
void setMilliseconds(int64_t timeToSet);
void setSeconds(int64_t timeToSet);
void displayFault(int start, int stop);
void add_reset_button();
void del_reset_button();
void add_vorlaeufig();
void remove_vorlaeufig();

/* End of Adaption */

void reset_btn_event_cb(lv_event_t *e);

#define SEVEN_SEGMENT_SET_TIME 0
#define SEVEN_SEGMENT_NETWORK_FAULT 1
#define SEVEN_SEGMENT_COUNTDOWN 2
#define SEVEN_SEGMENT_COUNTDOWN_RESET 3
#define SEVEN_SEGMENT_STORE_TO_HISTORY 4
#define SEVEN_SEGMENT_SENSOR_STATUS 5
#define SEVEN_SEGMENT_INCREASE_FAULT 6
#define SEVEN_SEGMENT_INCREASE_REFUSAL 7
#define SEVEN_SEGMENT_RESET_FAULT_REFUSAL 8
#define SEVEN_SEGMENT_DIS 9
#define SEVEN_SEGMENT_TEMP_TIME 10
#define SEVEN_SEGMENT_DIS_PREVIEW 11
#define SEVEN_SEGMENT_DIS_PREVIEW_REVERT 12
#define SEVEN_SEGMENT_DIS_PREVIEW_CONFIRM 13
#define SEVEN_SEGMENT_OTA_STATUS 14
#define SEVEN_SEGMENT_COMPETITOR 15

/* LCD size */
#define LCD_H_RES (480)
#define LCD_V_RES (320)

/* LCD settings */
#define LCD_SPI_NUM (SPI2_HOST)
#define LCD_PIXEL_CLK_HZ (40 * 1000 * 1000)
#define LCD_CMD_BITS (8)
#define LCD_PARAM_BITS (8)
#define LCD_COLOR_SPACE (ESP_LCD_COLOR_SPACE_BGR)
#define LCD_BITS_PER_PIXEL (16)
#define LCD_DRAW_BUFF_DOUBLE (1)
#define LCD_DRAW_BUFF_HEIGHT (15)
#define LCD_BL_ON_LEVEL (1)

#define USE_TOUCH 0

esp_err_t app_lcd_init(void);
void lvgl_touch_cb(lv_indev_drv_t *drv, lv_indev_data_t *data);
esp_err_t app_lvgl_init(void);

#endif
