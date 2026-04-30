idf_component_register(
    SRCS "main.c"
    INCLUDE_DIRS "."
    REQUIRES esp_psram spi_flash esp_wifi esp_netif esp_event nvs_flash driver esp_driver_uart esp_driver_gpio esp_driver_usb_serial_jtag
    )
