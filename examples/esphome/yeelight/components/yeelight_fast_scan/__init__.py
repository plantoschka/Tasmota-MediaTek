import esphome.codegen as cg
import esphome.config_validation as cv

CONFIG_SCHEMA = cv.Schema({})


async def to_code(config):
    cg.add_build_flag("-Wl,--wrap=esp_wifi_scan_start")
    cg.add_build_flag("-Wl,--undefined=__wrap_esp_wifi_scan_start")
