idf_component_register(SRCS "testADC.cpp"
                       PRIV_REQUIRES spi_flash esp_driver_gpio led_strip
                       INCLUDE_DIRS "")
