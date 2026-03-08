# RackBridge plugin Makefile

RACK_DIR ?= /usr/share/vcvrack

FLAGS +=
CFLAGS +=
LDFLAGS += -ldatachannel

# Override SDK's -std=c++11 (EXTRA_CXXFLAGS is appended after compile.mk's defaults)
EXTRA_CXXFLAGS += -std=c++17

SOURCES += src/plugin.cpp
SOURCES += src/Bridge.cpp
SOURCES += src/BridgeServer.cpp
SOURCES += src/RpcHandler.cpp
SOURCES += src/UiHandler.cpp

# SVG panel build: convert text to paths
SVG_SOURCES := $(wildcard res/src/*.svg)
SVG_TARGETS := $(patsubst res/src/%.svg,res/%.svg,$(SVG_SOURCES))

res/%.svg: res/src/%.svg scripts/convert-svg.sh
	scripts/convert-svg.sh $< $@

svg: $(SVG_TARGETS)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*)

include $(RACK_DIR)/plugin.mk
