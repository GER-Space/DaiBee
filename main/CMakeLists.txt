set(daibee_priv_requires nvs_flash esp_driver_uart esp_driver_gpio esp_timer app_update)
# The registry version of esp-zigbee-lib is linked via idf_component.yml;
# a local copy (DAIBEE_ZIGBEE_LIB) has to be required explicitly.
if(DEFINED ENV{DAIBEE_ZIGBEE_LIB})
    list(APPEND daibee_priv_requires esp-zigbee-lib)
endif()

idf_component_register(
    SRCS
        "main.cpp"
        "ac/AcState.cpp"
        "ac/FakeAircon.cpp"
        "ac/S21Aircon.cpp"
        "ac/S21Link.cpp"
        "ac/S21Protocol.cpp"
        "bridge/Bridge.cpp"
        "zigbee/ZbDevice.cpp"
        "zigbee/ThermostatEp.cpp"
        "zigbee/DaiBeeCluster.cpp"
        "zigbee/OtaClient.cpp"
        "zigbee/OtaFileParser.c"
        "util/ResetButton.cpp"
        "util/Diagnostics.cpp" "util/RunHours.cpp" "util/DryOutStore.cpp"
        "bridge/DryOut.cpp"
        "bridge/SelfClean.cpp"
    INCLUDE_DIRS "."
    PRIV_REQUIRES ${daibee_priv_requires}
)
