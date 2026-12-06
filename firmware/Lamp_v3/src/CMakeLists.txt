idf_component_register(SRCS "main.cpp" "scenes.cpp" "web.cpp" "hub.cpp" "ota.cpp"
                       INCLUDE_DIRS "."
                       EMBED_TXTFILES "panel.html" "release-public.pem"
                       PRIV_REQUIRES app_update mbedtls bootloader_support esp_driver_usb_serial_jtag esp_event esp_http_client
                                     esp_http_server esp_hw_support esp_netif esp_timer esp_wifi json lwip mdns nvs_flash)
