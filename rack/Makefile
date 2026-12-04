RACK_DIR ?= $(HOME)/src/Rack-SDK

CORE_DIR := $(abspath ..)
CORE_BUILD := build-core
CORE_LIBS := $(CORE_BUILD)/libreplacer_core.a $(CORE_BUILD)/libpffft.a

FLAGS += -I$(CORE_DIR)/core/include
EXTRA_CXXFLAGS += -std=c++17
# Bind our pffft to the copy inside this plugin rather than any copy exported by Rack.
LDFLAGS += -Wl,-Bsymbolic -pthread

SOURCES += $(wildcard src/*.cpp)
OBJECTS += $(CORE_LIBS)

DISTRIBUTABLES += res
DISTRIBUTABLES += $(wildcard LICENSE*)

# The core is built by its own CMake project (O2, no fast-math) and linked in as static libraries.
# FORCE makes CMake decide what is out of date, so edits to the core are never linked against a stale library.
# Clean build directory first to handle different build paths (local vs CI/CD)
$(CORE_LIBS) &: FORCE
	rm -rf $(CORE_BUILD)
	cmake -S $(CORE_DIR) -B $(CORE_BUILD) -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON
	cmake --build $(CORE_BUILD) --target replacer_core pffft -j

include $(RACK_DIR)/plugin.mk

FORCE:
.PHONY: FORCE
