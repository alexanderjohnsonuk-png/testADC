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

//----------Tag ID assignments-----------
static const char* TAG_SYS = "SYSTEM_SAYS"; //logs from system info task
static const char* TAG_ADC = "ADC_SAYS"; //logs from ADC task
static const char* TAG_LED = "LED_SAYS"; //logs from LED task

//---------Pin Definitions------------
#define LED_GPIO        GPIO_NUM_18
#define SPI_CS_GPIO     GPIO_NUM_34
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
static uint16_t ADC_sample(uint8_t channel)
{
    uint16_t tx_data = (uint16_t)(channel & 0x07) << 11; // channel address in bits [13:11]
    uint8_t tx_buf[2] = { (uint8_t)(tx_data >> 8), (uint8_t)(tx_data & 0xFF) };
    uint8_t rx_buf[2] = { 0, 0 };

    spi_transaction_t t = {
        .length    = 16,        // 16 clock cycles per ADC conversion
        .tx_buffer = tx_buf,
        .rx_buffer = rx_buf,
    };
    ESP_ERROR_CHECK(spi_device_transmit(spi_handle, &t));

    return ((uint16_t)rx_buf[0] << 8 | rx_buf[1]) & 0x0FFF; // mask to 12 bits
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
       
       // static uint16_t simVal = 0;      // simulated ADC value, persists between loop iterations
        //static bool sweepUp = true;      // direction of sweep

        uint16_t sample = ADC_sample(ADC_CHANNEL); // read current ADC value (0–4095)

         // --- SIMULATED ADC SWEEP (replace with ADC_sample(ADC_CHANNEL) when testing hardware) ---
       /*uint16_t sample = simVal;

        if(sweepUp){
            simVal += 100;           // step size — increase for faster sweep
            if(simVal >= 4095){ simVal = 4095; sweepUp = false; }
        } else {
            simVal -= 100;
            if(simVal <= 0){ simVal = 0; sweepUp = true; }
        }*/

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



///////////////MAIN///////////////


extern "C" void app_main(void){

    // Initialise peripherals before tasks start
    led_init();
    spi_init();
    
    // Create mutex to protect shared ADCval variable
    ADCval_mutex = xSemaphoreCreateMutex();

    xTaskCreate(ADC_task, "ADC", 4096, NULL, 5, NULL); // calls ADC task function
    xTaskCreate(LED_task, "LED", 4096, NULL, 5, NULL); // calls LED task function


    ESP_LOGI(TAG_SYS, "Program start");
    vTaskDelete(NULL);
}
