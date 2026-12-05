# The SoH model headers are read straight from the ML side of the repo, so
# there's only one copy of them. Retrain the model and the next build picks
# up the new headers with no copying.
set(SOH_MODEL_HEADERS "${CMAKE_CURRENT_LIST_DIR}/../../ml/models/c_headers")
if(NOT EXISTS "${SOH_MODEL_HEADERS}/model_data.h")
    message(FATAL_ERROR "Can't find the SoH model headers in ${SOH_MODEL_HEADERS}. "
                        "The firmware folder has to sit next to ml/ in the repo.")
endif()

idf_component_register(
    SRCS
        "main.c"
        "bms_hal_esp32.c"
        "fault_state_machine.c"
        "balancing.c"
        "telemetry.c"
        "soh_features.c"
        "soh_model.cc"
    INCLUDE_DIRS "." "${SOH_MODEL_HEADERS}"
        REQUIRES esp_driver_gpio esp_driver_ledc esp_adc esp_timer
)