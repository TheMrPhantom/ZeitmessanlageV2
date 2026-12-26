#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "ButtonInput.h"
#include "Keyboard.h"
#include "Button.h"
#include "GPIOPins.h"
#include "SevenSegment.h"
#include "Buzzer.h"
#include "Timer.h"
#include "TimepanelClient.h"

#if CONFIG_START
#define STATION_TYPE 0
#elif CONFIG_STOP
#define STATION_TYPE 1
#endif

extern QueueHandle_t buttonInterruptQueue;
extern QueueHandle_t buttonQueue;
extern QueueHandle_t resetQueue;
extern QueueHandle_t sevenSegmentQueue;
extern QueueHandle_t buzzerQueue;
extern TaskHandle_t sevenSegmentTask;
extern QueueHandle_t loraSendQueue;

extern int stop_id;
static const char *TAG = "BUTTON_INPUT";
const int sensorButtonPins[] = {BUTTON_INPUT_GPIO_TYPE_ACTIVATE,
                                BUTTON_INPUT_GPIO_TYPE_DIS,
                                BUTTON_INPUT_GPIO_TYPE_FAULT,
                                BUTTON_INPUT_GPIO_TYPE_REFUSAL,
                                BUTTON_INPUT_GPIO_TYPE_RESET};

#define BUTTON_COUNT (sizeof(sensorButtonPins) / sizeof(sensorButtonPins[0]))

typedef struct
{
    bool pressed;
    TickType_t last_press;
    TickType_t last_release;
    TickType_t observed_at;
} button_input_state_t;

static bool accept_button_transition(button_input_state_t *state, const sensor_interrupt_t *event)
{
    // A GPIO reconciliation can already have observed a newer state by the
    // time a delayed interrupt reaches the queue.
    if ((int32_t)(event->captured_at - state->observed_at) < 0)
    {
        return false;
    }
    state->observed_at = event->captured_at;

    bool pressed = event->edge == GPIO_INTR_NEGEDGE;
    if (pressed == state->pressed)
    {
        return false;
    }
    if (!pressed && state->pressed &&
        (TickType_t)(event->captured_at - state->last_press) < pdMS_TO_TICKS(3) &&
        gpio_get_level(event->pinNumber) == 0)
    {
        // Do not turn contact bounce captured at the start of a held DIS
        // button into an early short press when the task catches up later.
        return false;
    }
    state->pressed = pressed;

    if (pressed)
    {
        // After a long hold, the press cooldown has already expired. Debounce
        // reset against its release too, so release bounce cannot cancel the
        // parcours timer that the same hold just started.
        if (event->pinNumber == BUTTON_INPUT_GPIO_TYPE_RESET &&
            (TickType_t)(event->captured_at - state->last_release) < pdMS_TO_TICKS(300))
        {
            return false;
        }
        if ((TickType_t)(event->captured_at - state->last_press) < pdMS_TO_TICKS(300))
        {
            return false;
        }
        state->last_press = event->captured_at;
    }
    else
    {
        state->last_release = event->captured_at;
    }
    return true;
}

bool sensors_active = false;
extern char *pc_programm;

static void show_dis_press_feedback()
{
    if (sensors_active)
    {
        SevenSegmentDisplay toSendSevenSegment;
        toSendSevenSegment.type = SEVEN_SEGMENT_DIS_PREVIEW;
        xQueueSend(sevenSegmentQueue, &toSendSevenSegment, pdMS_TO_TICKS(500));
        xQueueSend(buzzerQueue, &(int){BUZZER_BUTTON_PRESS}, 0);
    }
}

static void confirm_dis_press_feedback()
{
    SevenSegmentDisplay toSendSevenSegment;
    toSendSevenSegment.type = SEVEN_SEGMENT_DIS_PREVIEW_CONFIRM;
    xQueueSend(sevenSegmentQueue, &toSendSevenSegment, pdMS_TO_TICKS(500));
}

static void revert_dis_press_feedback()
{
    SevenSegmentDisplay toSendSevenSegment;
    toSendSevenSegment.type = SEVEN_SEGMENT_DIS_PREVIEW_REVERT;
    xQueueSend(sevenSegmentQueue, &toSendSevenSegment, pdMS_TO_TICKS(500));
}

static void send_dis_key_to_pc()
{
    if (sensors_active)
    {
        BaseType_t result = sendKey(HID_KEY_D);
        ESP_LOGI(TAG, "Result of sending key: %i", result);
        timepanel_send_dis();
    }
    else
    {
        if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
        {
            sendKey(HID_KEY_N);
        }
        ESP_LOGI(TAG, "Sensors are not active");
    }
}

static void queue_reset_button_command(int command)
{
    if (xQueueSend(resetQueue, &command, pdMS_TO_TICKS(50)) != pdTRUE)
    {
        ESP_LOGW(TAG, "Could not queue Reset button action");
        return;
    }

    if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
    {
        if (sensors_active)
        {
            printf("e00000,00\n");
        }
        else if (IS_THS_MODE)
        {
            sendKey(HID_KEY_N);
        }
        // else if (IS_SIMPLE_AGILITY_MODE)
        // {
        //     sendKey(HID_KEY_N);
        // }
    }
}

static void IRAM_ATTR gpio_interrupt_handler(void *args)
{
    int pinNumber = (int)args;
    int edge = gpio_get_level(pinNumber) == 0 ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE;
    sensor_interrupt_t sensor_interrupt;
    sensor_interrupt.pinNumber = pinNumber;
    sensor_interrupt.edge = edge;
    sensor_interrupt.captured_at = xTaskGetTickCountFromISR();
    xQueueSendFromISR(buttonInterruptQueue, &sensor_interrupt, NULL);
}

void init_button_pins()
{
    ESP_LOGI(TAG, "Configuring IO");
    for (int i = 0; i < sizeof(sensorButtonPins) / sizeof(int); i++)
    {

        gpio_config_t io_conf;
        io_conf.intr_type = GPIO_INTR_ANYEDGE;              // any edge
        io_conf.pin_bit_mask = 1ULL << sensorButtonPins[i]; // select pin
        io_conf.mode = GPIO_MODE_INPUT;                     // input mode
        io_conf.pull_up_en = GPIO_PULLUP_ENABLE;            // enable pull-up mode
        io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;       // disable pull-down mode (was not possible only with PULLUP_ENABLE.)
        gpio_config(&io_conf);
    }

    ESP_LOGI(TAG, "Done configuring IO");

    for (int i = 0; i < sizeof(sensorButtonPins) / sizeof(int); i++)
    {
        ESP_LOGI(TAG, "Configuring ISR for Pin %i", sensorButtonPins[i]);
        gpio_isr_handler_add(sensorButtonPins[i], gpio_interrupt_handler, (void *)sensorButtonPins[i]);
    }

    ESP_LOGI(TAG, "Done configuring ISR");
}

void Button_Input_Task(void *params)
{
    ESP_LOGI(TAG, "Setting up Buttons");
    init_button_pins();

    sensor_interrupt_t sensor_interrupt;

    const TickType_t reset_release_settle_time = pdMS_TO_TICKS(30);
    TickType_t reset_pressed = xTaskGetTickCount();
    TickType_t reset_released = reset_pressed - reset_release_settle_time;
    TickType_t dis_pressed = reset_pressed;
    bool reset_press_pending = false;
    bool dis_ignore_until_release = false;
    bool dis_press_pending = false;
    bool dis_long_press_sent = false;
    bool dis_feedback_shown = false;

    bool canContinue = false;
    while (!canContinue)
    {
        xQueueReceive(buttonInterruptQueue, &sensor_interrupt, portMAX_DELAY);
        canContinue = true;
        if (sensor_interrupt.pinNumber == BUTTON_INPUT_GPIO_TYPE_ACTIVATE)
        {
            pc_programm = "webmelden";
            ESP_LOGI(TAG, "Program set to webmelden");
        }
        else if (sensor_interrupt.pinNumber == BUTTON_INPUT_GPIO_TYPE_FAULT)
        {
            pc_programm = "simple-agility";
            ESP_LOGI(TAG, "Program set to simple-agility");
        }
        else if (sensor_interrupt.pinNumber == BUTTON_INPUT_GPIO_TYPE_REFUSAL)
        {
            pc_programm = "ths";
            ESP_LOGI(TAG, "Program set to ths");
        }
        else
        {
            canContinue = false;
        }
    }

    xTaskNotifyGive(sevenSegmentTask);

    button_input_state_t button_state[BUTTON_COUNT];
    for (size_t i = 0; i < BUTTON_COUNT; i++)
    {
        // The button used to choose the PC program must be released before it
        // can perform its normal action.
        TickType_t now = xTaskGetTickCount();
        button_state[i].pressed = gpio_get_level(sensorButtonPins[i]) == 0;
        button_state[i].last_press = now - pdMS_TO_TICKS(300);
        button_state[i].last_release = now - pdMS_TO_TICKS(300);
        button_state[i].observed_at = now;
    }

    while (true)
    {
        bool queued_event = xQueueReceive(buttonInterruptQueue, &sensor_interrupt, pdMS_TO_TICKS(20)) == pdTRUE;
        if (queued_event)
        {
            vTaskDelay(pdMS_TO_TICKS(3));
        }

        // Consume captured edges before sampling GPIOs, so a short press and
        // release queued during a blocking USB transfer both remain visible.
        size_t poll_index = 0;
        while (queued_event || poll_index < BUTTON_COUNT)
        {
            sensor_interrupt_t event = sensor_interrupt;
            if (!queued_event)
            {
                event.pinNumber = sensorButtonPins[poll_index++];
                event.edge = gpio_get_level(event.pinNumber) == 0 ? GPIO_INTR_NEGEDGE : GPIO_INTR_POSEDGE;
                event.captured_at = xTaskGetTickCount();
            }
            else
            {
                queued_event = xQueueReceive(buttonInterruptQueue, &sensor_interrupt, 0) == pdTRUE;
            }

            size_t i = 0;
            while (i < BUTTON_COUNT && sensorButtonPins[i] != event.pinNumber)
            {
                i++;
            }
            if (i == BUTTON_COUNT || !accept_button_transition(&button_state[i], &event))
            {
                continue;
            }

            ESP_LOGI(TAG, "Button transition on Pin: %i with state %i", event.pinNumber, event.edge);

            if (event.pinNumber == BUTTON_INPUT_GPIO_TYPE_RESET)
            {
                if (event.edge == GPIO_INTR_POSEDGE)
                {
                    reset_released = event.captured_at;
                }
                else
                {
                    // Finish a released press before a later press from the same queue batch.
                    if (reset_press_pending)
                    {
                        queue_reset_button_command(TIMER_RESET);
                    }
                    reset_pressed = event.captured_at;
                    reset_press_pending = true;
                }
            }
            else if (event.edge == GPIO_INTR_POSEDGE && event.pinNumber == BUTTON_INPUT_GPIO_TYPE_DIS)
            {
                if (dis_press_pending && !dis_long_press_sent)
                {
                    send_dis_key_to_pc();
                    if (dis_feedback_shown)
                    {
                        confirm_dis_press_feedback();
                    }
                }
                dis_press_pending = false;
                dis_feedback_shown = false;
                if (dis_ignore_until_release)
                {
                    // Apply the press debounce to the release of the shortcut.
                    button_state[i].last_press = event.captured_at;
                }
                dis_ignore_until_release = false;
            }
            else if (event.edge == GPIO_INTR_NEGEDGE)
            {
                ESP_LOGI(TAG, "Confirmed interrupt of Pin: %i", event.pinNumber);

                if (event.pinNumber == BUTTON_INPUT_GPIO_TYPE_ACTIVATE)
                {
                    if (IS_THS_MODE && sensors_active)
                    {
                        DogDogPacket *request_final_time = create_dogdog_packet_from_request_final_time_information(stop_id);
                        if (send_dogdog_packet(request_final_time) != pdTRUE)
                        {
                            ESP_LOGW(TAG, "Unable to queue final time request");
                        }

                        glow_state_t glow_state;
                        glow_state.state = 1;
                        glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_RESET;
                        xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));
                    }
                    if (IS_THS_MODE && !sensors_active)
                    {
                        sendKey(HID_KEY_S);
                    }

                    sensors_active = !sensors_active;

                    glow_state_t glow_state;
                    if (sensors_active)
                    {
                        glow_state.state = 1;
                        glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_ACTIVATE;
                        xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));
                    }
                    else
                    {
                        glow_state.state = 0;
                    }

                    if (IS_SIMPLE_AGILITY_MODE)
                    {
                        sendKey(HID_KEY_S);
                    }

                    ESP_LOGI(TAG, "Sensors are now %s", sensors_active ? "active" : "inactive");

                    glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_FAULT;
                    xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));

                    glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_REFUSAL;
                    xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));

                    glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_DIS;
                    xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));
                }
                else if (event.pinNumber == BUTTON_INPUT_GPIO_TYPE_DIS)
                {
                    if (dis_ignore_until_release)
                    {
                        continue;
                    }
                    dis_pressed = event.captured_at;
                    dis_press_pending = true;
                    dis_long_press_sent = false;
                    show_dis_press_feedback();
                    dis_feedback_shown = sensors_active;
                }
                else
                {
                    if (sensors_active)
                    {
                        if (event.pinNumber == BUTTON_INPUT_GPIO_TYPE_FAULT)
                        {
                            BaseType_t result = sendKey(HID_KEY_F);
                            timepanel_send_fault_increment();
                            SevenSegmentDisplay toSendSevenSegment;
                            toSendSevenSegment.type = SEVEN_SEGMENT_INCREASE_FAULT;
                            xQueueSend(sevenSegmentQueue, &toSendSevenSegment, 0);
                            xQueueSend(buzzerQueue, &(int){BUZZER_BUTTON_PRESS}, 0);
                            ESP_LOGI(TAG, "Result of sending key: %i", result);
                        }
                        else if (event.pinNumber == BUTTON_INPUT_GPIO_TYPE_REFUSAL)
                        {
                            BaseType_t result = pdFALSE;
                            if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
                            {
                                result = sendKey(HID_KEY_V);
                            }
                            else if (strcmp(pc_programm, "webmelden") == 0)
                            {
                                result = sendKey(HID_KEY_R);
                            }

                            timepanel_send_refusal_increment();
                            SevenSegmentDisplay toSendSevenSegment;
                            toSendSevenSegment.type = SEVEN_SEGMENT_INCREASE_REFUSAL;
                            xQueueSend(sevenSegmentQueue, &toSendSevenSegment, 0);
                            xQueueSend(buzzerQueue, &(int){BUZZER_BUTTON_PRESS}, 0);
                            ESP_LOGI(TAG, "Result of sending key: %i", result);
                        }
                    }
                    else
                    {
                        ESP_LOGI(TAG, "Sensors are not active");
                    }
                }
            }
        }

        TickType_t now = xTaskGetTickCount();
        const bool reset_held = gpio_get_level(BUTTON_INPUT_GPIO_TYPE_RESET) == 0;
        const bool dis_held = gpio_get_level(BUTTON_INPUT_GPIO_TYPE_DIS) == 0;
        const bool countdown_pending = reset_held && reset_press_pending;

        if (!dis_held)
        {
            dis_ignore_until_release = false;
        }

        if (reset_press_pending && !reset_held &&
            (TickType_t)(now - reset_released) >= reset_release_settle_time)
        {
            reset_press_pending = false;
            queue_reset_button_command(TIMER_RESET);
        }
        else if (countdown_pending && (TickType_t)(now - reset_pressed) > pdMS_TO_TICKS(1000))
        {
            reset_press_pending = false;
            if (dis_held)
            {
                dis_ignore_until_release = true;
                dis_press_pending = false;
                if (dis_feedback_shown)
                {
                    revert_dis_press_feedback();
                    dis_feedback_shown = false;
                }
            }

            queue_reset_button_command(dis_held ? TIMER_START_HELPER_PAUSE : TIMER_START_PARCOURS);
        }

        // A pending Reset hold can consume DIS as the Helferpause shortcut.
        if (!countdown_pending && dis_held && dis_press_pending && !dis_long_press_sent &&
            (TickType_t)(now - dis_pressed) > pdMS_TO_TICKS(1500))
        {
            dis_long_press_sent = true;
            if (dis_feedback_shown)
            {
                revert_dis_press_feedback();
                dis_feedback_shown = false;
            }

            // Let the timer task own all 64-bit timer state, including restarts.
            int command = TIMER_RESTART_LAST_TRIGGER;
            if (xQueueSend(resetQueue, &command, 0) != pdTRUE)
            {
                ESP_LOGW(TAG, "Could not queue timer restart");
            }
        }
    }
}
