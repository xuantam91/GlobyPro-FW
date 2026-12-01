set(srcs "")
if(CONFIG_SD_CARD_ENABLE)
    list(APPEND srcs "sd_card.cc")
    if(CONFIG_SD_CARD_MMC_INTERFACE)
        list(APPEND srcs "sdmmc.cc")
    endif()
    if(CONFIG_SD_CARD_SPI_INTERFACE)
        list(APPEND srcs "sdspi.cc")
    endif()
endif()

idf_component_register(
    SRCS ${srcs}
    INCLUDE_DIRS "include"
    REQUIRES driver fatfs sdmmc esp_driver_sdmmc esp_driver_sdspi
)
