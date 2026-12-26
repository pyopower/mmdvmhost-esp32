file(GLOB HOST_SRCS "host/*.cpp")
# Pantallas, controladores y utilidades de Linux que aquí no hacen falta
list(FILTER HOST_SRCS EXCLUDE REGEX "/(RemoteCommand|Nextion|TFTSurenoo|LCDproc|HD44780|OLED|CASTInfo|NetworkInfo|I2CController|PseudoTTYController|UARTController|ModemSerialPort|Thread|Log)\\.cpp$")
file(GLOB PORT_SRCS "port/*.cpp")
idf_component_register(SRCS ${HOST_SRCS} ${PORT_SRCS}
  INCLUDE_DIRS "port/include" "host"
  REQUIRES pthread lwip esp_driver_uart esp_timer usb)
target_compile_definitions(${COMPONENT_LIB} PRIVATE HAVE_LOG_H=1 main=mmdvmhost_main)
target_compile_options(${COMPONENT_LIB} PRIVATE -w -fpermissive)
