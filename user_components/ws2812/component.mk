COMPONENT_SRCDIRS := .
COMPONENT_ADD_INCLUDEDIRS := .

# Only one implementation of the common API may be linked.
WS2812_BACKEND ?= uart
ifeq ($(WS2812_BACKEND),uart)
COMPONENT_OBJS := ws2812_uart.o
else ifeq ($(WS2812_BACKEND),gpio)
COMPONENT_OBJS := ws2812_gpio.o
else ifeq ($(WS2812_BACKEND),i2s)
ifneq ($(WS2812_ENABLE_EXPERIMENTAL_I2S),1)
$(error I2S is experimental; set WS2812_ENABLE_EXPERIMENTAL_I2S=1 explicitly)
endif
COMPONENT_OBJS := ws2812_i2s.o
else
$(error Unsupported WS2812_BACKEND '$(WS2812_BACKEND)')
endif
