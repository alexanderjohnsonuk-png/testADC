//Generative AI was used to help develop this code. Functions were generate based on flowcharts made by me, but generative AI assissted with implementing the functions, using the ESP APIs and more


#include <stdio.h>
#include <inttypes.h>
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_system.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "led_strip.h"
#include "MSM_CAN.hpp"

//----------Tag ID assignments-----------
static const char* TAG_SYS = "SYSTEM_SAYS"; //logs from system info task
static const char* TAG_ADC = "ADC_SAYS"; //logs from ADC task
static const char* TAG_LED = "LED_SAYS"; //logs from LED task
static const char* TAG_CAN = "CAN_SAYS"; //logs from CAN task

//---------Pin Definitions------------
#define CAN_TX          GPIO_NUM_4
#define CAN_RX          GPIO_NUM_5
#define LED_GPIO        GPIO_NUM_18
#define SPI_CS_GPIO     GPIO_NUM_10
#define SPI_MOSI_GPIO   GPIO_NUM_35
#define SPI_SCLK_GPIO   GPIO_NUM_36
#define SPI_MISO_GPIO   GPIO_NUM_37
#define ADC_CHANNEL     4

//------------Peripheral handles--------------
static led_strip_handle_t led_strip;
static spi_device_handle_t spi_handle;
//-----------Shared variable + mutex---------------
// ADCval is written by ADC_task and read by LED_task.
// The mutex ensures only one task accesses it at a time.
static uint16_t ADCval = 0;
static SemaphoreHandle_t ADCval_mutex;

///////////FUNCTIONS//////////////

//------------ADC sample function-------------
// Sends a 16-bit SPI transaction to the ADC128S022.
// Returns a 12-bit result (0–4095) for the given channel.
// Robust ADC128S022 sampler for pipelined output.
// REQUIREMENTS:
// 1) spi_device_interface_config_t.dev_cfg.spics_io_num = -1  (manual CS)
// 2) SPI_CS_GPIO configured as output
// 3) CS held LOW continuously (do NOT let it go high between samples)
static uint16_t ADC_sample(uint8_t channel)
{
    channel &= 0x07;
    // ADD[2:0] in bits [13:11]
    const uint16_t cmd = (uint16_t)channel << 11;
    const uint8_t tx[2] = { (uint8_t)(cmd >> 8), (uint8_t)(cmd & 0xFF) };
    uint8_t rx[2] = {0, 0};
    spi_transaction_t t = {0};
    t.length    = 16;      // bits
    t.tx_buffer = tx;
    t.rx_buffer = rx;
    // Prime once after boot so the pipeline is definitely running.
    // (First word after a cold start can be undefined / not your channel.)
    static bool primed = false;
    if (!primed) {
        // throw away one frame
        esp_err_t e = spi_device_polling_transmit(spi_handle, &t);
        if (e != ESP_OK) return 0;
        primed = true;
    }
    esp_err_t err = spi_device_polling_transmit(spi_handle, &t);
    if (err != ESP_OK) return 0;
    const uint16_t raw = ((uint16_t)rx[0] << 8) | (uint16_t)rx[1];
    return raw & 0x0FFF;
}



//-------------peripheral initialisation------------------
static void led_init(void)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num = LED_GPIO,
        .max_leds       = 1,
    };
    led_strip_rmt_config_t rmt_config = {
        .resolution_hz  = 10 * 1000 * 1000,
    };
    ESP_ERROR_CHECK(led_strip_new_rmt_device(&strip_config, &rmt_config, &led_strip));
    led_strip_clear(led_strip); // LED off at startup
}
static void spi_init(void)
{
    spi_bus_config_t bus_cfg = {
        .mosi_io_num   = SPI_MOSI_GPIO,
        .miso_io_num   = SPI_MISO_GPIO,
        .sclk_io_num   = SPI_SCLK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_DISABLED));
    spi_device_interface_config_t dev_cfg = {
        .mode           = 0,                // CPOL=0, CPHA=0
        .clock_speed_hz = 1 * 1000 * 1000, // 1 MHz — within ADC128S022's 0.8–3.2 MHz range
        .spics_io_num   = SPI_CS_GPIO,
        .queue_size     = 1,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev_cfg, &spi_handle));
}



///////////////TASKS/////////////////

//------------ADC task------------------
static void ADC_task(void* arg){
    (void)arg; //makes compiler run without needing to receive info
    
    while(1){
       
       
        uint16_t sample = ADC_sample(ADC_CHANNEL); // read current ADC value (0–4095)
       
        xSemaphoreTake(ADCval_mutex, portMAX_DELAY);// Take the mutex before writing to the shared variable
        ADCval = sample;
        xSemaphoreGive(ADCval_mutex); // release mutex so LED task can read it
        vTaskDelay(pdMS_TO_TICKS(100)); //delay so function doesn't repeat instantly
        ESP_LOGI(TAG_ADC, "ADC value: %d", sample); //prints ADC value
    }
}
//-----------LED task--------------
static void LED_task(void* arg){
    (void)arg; //makes compiler run without needing to receive info
    
    while(1){
       
        
        xSemaphoreTake(ADCval_mutex, portMAX_DELAY);// Take the mutex before reading the shared variable
        uint16_t localADC = ADCval;
        xSemaphoreGive(ADCval_mutex); // release mutex as soon as we have a local copy
        uint8_t brightness = localADC >> 4;// Scale 12-bit ADC value (0–4095) down to 8-bit LED range (0–255)
        // Set all three colour channels equally — brightness only, no hue change
        led_strip_set_pixel(led_strip, 0, brightness, brightness, brightness);
        led_strip_refresh(led_strip); // send data to LED
       
        vTaskDelay(pdMS_TO_TICKS(100)); //delay so function doesn't repeat instantly
        ESP_LOGI(TAG_LED, "LED brightness: %d", brightness); //prints LED value
    }
}

static void CAN_task(void* arg){
    (void)arg;
    
    MSM_CAN::init(CAN_RX, CAN_TX); //pass GPIO pins to the CAN library
    uint8_t data_packet[8] = {0}; //declare packet   
    uint16_t can_adc_value = 0; //copy of adc value that is local to this task (prevents us keeping mutex open too long)
    
    while(1){
        
        xSemaphoreTake(ADCval_mutex, portMAX_DELAY); //take mutex
        uint16_t can_adc_value = ADCval; //copy adc value to local value in task
        xSemaphoreGive(ADCval_mutex); //give back mutex 

        MSM_CAN::clear_payload(data_packet);
        MSM_CAN::pack_u16(data_packet, 0, can_adc_value);
        
        MSM_CAN::send_msg(0x501, data_packet);
        ESP_LOGI(TAG_CAN, "Packet sent!");
        
        vTaskDelay(pdMS_TO_TICKS(50)); 

    }
}


///////////////MAIN///////////////

extern "C" void app_main(void){
    // Initialise peripherals before tasks start
    led_init();
    spi_init();
    
    // Create mutex to protect shared ADCval variable
    ADCval_mutex = xSemaphoreCreateMutex();
    xTaskCreate(ADC_task, "ADC", 4096, NULL, 5, NULL); // calls ADC task function
    xTaskCreate(LED_task, "LED", 4096, NULL, 5, NULL); // calls LED task function
    xTaskCreate(CAN_task, "CAN", 4096, NULL, 5, NULL); // calls CAN task fucntion
    ESP_LOGI(TAG_SYS, "Program start");
}

