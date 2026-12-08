idf_component_register(
    SRCS
        "app_main.c"
        "output_audio.c"
        "output_avrcp_meta.c"
        "output_meta_cache.c"
        "output_bluetooth.c"
        "output_bt_role.c"
        "output_call_audio.c"
        "output_control.c"
        "output_fake_call.c"
        "output_hfp_ag.c"
        "output_peer_store.c"
        "output_policy.c"
        "output_sink_policy.c"
        "output_telemetry.c"
    INCLUDE_DIRS "."
    REQUIRES
        bt
        common
        esp_app_format
        esp_driver_gpio
        esp_driver_i2s
        esp_driver_uart
        esp_timer
        heap
        nvs_flash
)

# output_bt_role.c calls Bluedroid's internal role-switch API (no public one exists).
idf_component_get_property(bt_dir bt COMPONENT_DIR)
set_source_files_properties(output_bt_role.c PROPERTIES INCLUDE_DIRECTORIES
    "${bt_dir}/host/bluedroid/common/include;${bt_dir}/host/bluedroid/stack/include;${bt_dir}/common/osi/include;${bt_dir}/common/include")
