# Vendored: upstream "REQUIRES driver" does not work on IDF >= 6, where the
# 'driver' shim no longer provides (nor propagates) gpio/ledc headers. The
# sources only use driver/gpio.h, driver/ledc.h and esp_timer_get_time(),
# and the public headers expose none of them, so PRIV_REQUIRES suffices.
idf_component_register(
    SRC_DIRS "src" "src/port"
    INCLUDE_DIRS "include"
    PRIV_REQUIRES esp_driver_gpio esp_driver_ledc esp_timer)

# The protocol code is a straight port of a C++11 code base and leans on
# fall-through switch cases in a few decoders.
target_compile_options(${COMPONENT_LIB} PRIVATE
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-implicit-fallthrough>)
