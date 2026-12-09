idf_component_register(
    SRCS
        "app_main.c"
        "aec_gate.c"
        "audio_convert.c"
        "audio_router.c"
        "bt_afh.c"
        "bt_gateway.c"
        "gateway_state.c"
        "hfp_sco_fix.c"
        "link_uart.c"
        "media_meta_cache.c"
        "presence.c"
        "s31_peer_store.c"
        "s31_telemetry.c"
        "uac_lark.c"
    INCLUDE_DIRS "."
    PRIV_REQUIRES
        bt
        common
        esp_app_format
        esp_driver_i2s
        esp_driver_uart
        esp_timer
        esp-sr
        heap
        nvs_flash
        usb
        usb_host_uac
)

# hfp_sco_fix.c fixes a field in Bluedroid's HF client control block (no public API).
idf_component_get_property(bt_dir bt COMPONENT_DIR)
set_source_files_properties(hfp_sco_fix.c PROPERTIES INCLUDE_DIRECTORIES
    "${bt_dir}/host/bluedroid/common/include;${bt_dir}/host/bluedroid/stack/include;${bt_dir}/common/osi/include;${bt_dir}/common/include;${bt_dir}/host/bluedroid/bta/include;${bt_dir}/host/bluedroid/bta/hf_client/include")

# bt_afh.c sends an HCI command ESP-IDF has no call for, in Bluedroid's own command buffers.
set_source_files_properties(bt_afh.c PROPERTIES INCLUDE_DIRECTORIES
    "${bt_dir}/host/bluedroid/common/include;${bt_dir}/host/bluedroid/stack/include;${bt_dir}/host/bluedroid/hci/include;${bt_dir}/common/osi/include;${bt_dir}/common/include")
