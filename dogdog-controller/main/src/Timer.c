#include "Timer.h"
#include <stdio.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"
#include "SevenSegment.h"
#include "KeyValue.h"
#include "Buzzer.h"
#include "Button.h"
#include "GPIOPins.h"
#include "HornTimer.h"
#include "TimepanelClient.h"
#include "esp_timer.h"

extern QueueHandle_t sevenSegmentQueue;

extern QueueHandle_t resetQueue;
extern QueueHandle_t triggerQueue;
extern QueueHandle_t timeQueue;
extern QueueHandle_t buzzerQueue;
extern QueueHandle_t buttonQueue;

extern QueueSetHandle_t triggerAndResetQueue;
extern char *pc_programm;
extern bool isDis;

char *TIMER_TAG = "TIMER";
TimerTrigger timerTriggerCause;
int64_t timerTime = 0;
int64_t lastTriggerTime = 0;
int resetCause = 0;
bool timerIsRunning = false;
extern bool sensors_active;
static int64_t last_horn_broadcast_time = 0;
static int64_t timer_monotonic_start_us = 0;
static int64_t timer_initial_elapsed_us = 0;

static int64_t running_elapsed_us(void)
{
    // Wall-clock corrections must not change an ongoing run's displayed duration.
    return timer_initial_elapsed_us + esp_timer_get_time() - timer_monotonic_start_us;
}

void startTimer(int64_t timestamp)
{
    timerTime = timestamp;
    timerIsRunning = true;

    timeval_t current_time;
    gettimeofday(&current_time, NULL);
    int64_t elapsed_time = TIME_US(current_time) - timerTime;

    if (elapsed_time < 0)
    {
        ESP_LOGW(TIMER_TAG, "Negative elapsed time detected: %lld", elapsed_time);
        elapsed_time = 0; // Reset to zero if negative
    }
    timer_initial_elapsed_us = elapsed_time;
    timer_monotonic_start_us = esp_timer_get_time();

    horn_timer_broadcast_elapsed_us(elapsed_time);
    timepanel_send_start(elapsed_time / 1000);
    last_horn_broadcast_time = elapsed_time;

    if (sensors_active)
    {
        if (IS_SIMPLE_AGILITY_MODE || IS_THS_MODE)
        {
            // the programm is simple-agility
            // output the message: 's00024,65\n' (the time 24,65s padded to 5 digits with leading zeros)
            // time text is the time in seconds with 2 decimals and comma as decimal separator

            int64_t elapsed_time_ms = elapsed_time / 1000;
            printf("s%05" PRId64 ",%02" PRId64 "\n",
                   elapsed_time_ms / 1000, (elapsed_time_ms % 1000) / 10);
        }

        xQueueSend(buzzerQueue, &(int){BUZZER_TRIGGER}, 0);
    }

    glow_state_t glow_state;
    glow_state.state = 1;
    glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_RESET;
    xQueueSend(buttonQueue, &glow_state, 0);

    SevenSegmentDisplay toSend;
    toSend.type = SEVEN_SEGMENT_RESET_FAULT_REFUSAL;
    xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
    increaseKey("triggers");
}

void stopTimer()
{
    if (sensors_active)
    {
        xQueueSend(buzzerQueue, &(int){BUZZER_TRIGGER}, 0);
    }

    glow_state_t glow_state;
    glow_state.state = 0;
    glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_RESET;
    xQueueSend(buttonQueue, &glow_state, 0);
    timerIsRunning = false;
}

void Timer_Task(void *params)
{

    bool is_start_hurdle = false;

    while (true)
    {

        QueueHandle_t selectedQueue = xQueueSelectFromSet(triggerAndResetQueue, pdMS_TO_TICKS(10));
        if (selectedQueue != NULL)
        {
            if (selectedQueue == triggerQueue)
            {
                xQueueReceive(triggerQueue, &timerTriggerCause, 0);
                timeval_t now;
                gettimeofday(&now, NULL);
                int64_t now_us = TIME_US(now);
                if (timerTriggerCause.timestamp <= 0 ||
                    (timerTriggerCause.timestamp > now_us && timerTriggerCause.timestamp - now_us > 20000000) ||
                    ((timerIsRunning || timerTriggerCause.is_final_time) && timerTriggerCause.timestamp < timerTime) ||
                    (timerTriggerCause.is_final_time && timerTime == 0))
                {
                    ESP_LOGW(TIMER_TAG, "Ignoring invalid or stale trigger timestamp: %" PRId64, timerTriggerCause.timestamp);
                    continue;
                }
                if ((timerIsRunning || timerTriggerCause.is_final_time) &&
                    timerTriggerCause.timestamp - timerTime > running_elapsed_us() + 20000000)
                {
                    ESP_LOGW(TIMER_TAG, "Ignoring trigger from an incompatible clock epoch");
                    continue;
                }
                lastTriggerTime = timerTriggerCause.timestamp;
                ESP_LOGI(TIMER_TAG, "Received trigger! From start? -> %d", timerTriggerCause.is_start);
                ESP_LOGI(TIMER_TAG, "Trigger is final time? -> %d", timerTriggerCause.is_final_time);
                // The trigger was the sensor
                // Time not running
                if (!timerIsRunning)
                {
                    if (!IS_THS_MODE || timerTriggerCause.is_start) // Not THS mode or dedicated start trigger
                    {
                        is_start_hurdle = timerTriggerCause.is_start;

                        startTimer(timerTriggerCause.timestamp);
                        int64_t x = -1;
                        xQueueSend(timeQueue, &x, 0);
                        ESP_LOGI(TIMER_TAG, "Started timer");
                    }
                    else if (IS_THS_MODE && !timerTriggerCause.is_start && timerTriggerCause.is_final_time)
                    {
                        int64_t timeElapsedLocal = (timerTriggerCause.timestamp - timerTime) / 1000;
                        if (timeElapsedLocal < 0)
                        {
                            ESP_LOGW(TIMER_TAG, "Negative elapsed time detected: %lld", timeElapsedLocal);
                            timeElapsedLocal = 0; // Reset to zero if negative
                        }
                        stopTimer();

                        xQueueSend(timeQueue, &timeElapsedLocal, 0);
                        ESP_LOGI(TIMER_TAG, "Timer stopped. Elapsed time: %lld ms", timeElapsedLocal);
                        if (isDis)
                        {
                            timepanel_send_dis();
                        }

                        SevenSegmentDisplay toSend;
                        toSend.type = SEVEN_SEGMENT_STORE_TO_HISTORY;
                        toSend.time = timeElapsedLocal;
                        xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));

                        glow_state_t glow_state;
                        glow_state.state = 0;
                        glow_state.pinNumber = BUTTON_GLOW_GPIO_TYPE_RESET;
                        xQueueSend(buttonQueue, &glow_state, pdMS_TO_TICKS(50));
                    }
                }
                else if (timerIsRunning && (!IS_THS_MODE || !timerTriggerCause.is_start)) // In THS mode we only stop on the dedicated stop trigger
                {
                    int64_t timeElapsedLocal = (timerTriggerCause.timestamp - timerTime) / 1000;
                    if (timeElapsedLocal < 0)
                    {
                        ESP_LOGW(TIMER_TAG, "Negative elapsed time detected: %lld", timeElapsedLocal);
                        timeElapsedLocal = 0; // Reset to zero if negative
                    }
                    stopTimer();

                    xQueueSend(timeQueue, &timeElapsedLocal, 0);
                    ESP_LOGI(TIMER_TAG, "Timer stopped. Elapsed time: %lld ms", timeElapsedLocal);
                    if (isDis)
                    {
                        timepanel_send_dis();
                    }

                    if (!IS_THS_MODE)
                    {
                        SevenSegmentDisplay toSend;
                        toSend.type = SEVEN_SEGMENT_STORE_TO_HISTORY;
                        toSend.time = timeElapsedLocal;
                        xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
                    }
                    else
                    {
                        SevenSegmentDisplay toSend;
                        toSend.type = SEVEN_SEGMENT_TEMP_TIME;
                        toSend.time = timeElapsedLocal;
                        xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
                    }
                    ESP_LOGI(TIMER_TAG, "Stopped timer. Run was %" PRId64 "ms", timeElapsedLocal);
                }
                else if (timerIsRunning && timerTriggerCause.is_start == is_start_hurdle)
                {
                    // If we reach this point, it means the timer was running and we received a conflicting start/stop signal
                    ESP_LOGW(TIMER_TAG, "Conflicting timer signal received");
                }
            }
            else if (selectedQueue == resetQueue)
            {
                xQueueReceive(resetQueue, &resetCause, 0);
                if (resetCause == TIMER_RESTART_LAST_TRIGGER)
                {
                    if (lastTriggerTime > 0)
                    {
                        startTimer(lastTriggerTime);
                        int64_t restarted = -1;
                        xQueueSend(timeQueue, &restarted, 0);
                        ESP_LOGI(TIMER_TAG, "Restarted timer from last trigger timestamp: %" PRId64, lastTriggerTime);
                    }
                    else
                    {
                        ESP_LOGW(TIMER_TAG, "Cannot restart without a trigger timestamp");
                    }
                    continue;
                }
                stopTimer();
                timerTime = 0;
                horn_timer_broadcast_reset();
                const bool helper_pause = resetCause == TIMER_START_HELPER_PAUSE;
                const bool start_countdown = helper_pause || resetCause == TIMER_START_PARCOURS;
                if (!start_countdown)
                {
                    timepanel_send_reset();
                }

                int64_t x = -2;
                xQueueSend(timeQueue, &x, 0);

                SevenSegmentDisplay toSend = {.type = SEVEN_SEGMENT_COUNTDOWN_RESET};
                xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
                toSend.type = SEVEN_SEGMENT_RESET_FAULT_REFUSAL;
                xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
                toSend.type = SEVEN_SEGMENT_SET_TIME;
                xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));

                if (start_countdown)
                {
                    const uint32_t duration_ms = helper_pause ? CONFIG_HELPER_PAUSE_SECONDS * 1000U : 60 * 7 * 1000;
                    timepanel_send_parcours_timer(duration_ms, helper_pause);
                    toSend.type = SEVEN_SEGMENT_COUNTDOWN;
                    toSend.time = duration_ms;
                    toSend.helper_pause = helper_pause;
                    xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
                    ESP_LOGI(TIMER_TAG, "%s countdown started", helper_pause ? "Helferpause" : "Parcours");
                }
                else
                {
                    ESP_LOGI(TIMER_TAG, "Reset timer");
                }
            }
        }

        if (timerIsRunning)
        {
            int64_t elapsed_time = running_elapsed_us();

            if (elapsed_time < 0)
            {
                ESP_LOGW(TIMER_TAG, "Negative elapsed time detected: %lld", elapsed_time);
                elapsed_time = 0; // Reset to zero if negative
            }

            if (elapsed_time - last_horn_broadcast_time >= 250000)
            {
                horn_timer_broadcast_elapsed_us(elapsed_time);
                last_horn_broadcast_time = elapsed_time;
            }

            SevenSegmentDisplay toSend;
            toSend.type = SEVEN_SEGMENT_SET_TIME;
            toSend.time = elapsed_time / 1000;
            xQueueSend(sevenSegmentQueue, &toSend, pdMS_TO_TICKS(500));
        }
    }
}
