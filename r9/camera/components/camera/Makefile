# Native AArch64 GNU Make build. The host preview test also works on x86.
CXX ?= c++
LIBCAMERA_PREFIX ?= /usr
LIBCAMERA_LIBDIR ?= $(LIBCAMERA_PREFIX)/lib
BUILD ?= build
APP := $(BUILD)/daisy-camera
TEST := $(BUILD)/preview-test
CAMERA_FLAGS := -std=c++20 -O3 -mcpu=cortex-a53 -Wall -Wextra -pthread
DBUS_FLAGS := $(shell pkg-config --cflags --libs dbus-1)
CAMERA_LIBS := -lcamera -lcamera-base -lSDL2 -lSDL2_ttf -ljpeg -lintl

.PHONY: all check check-preview
.DELETE_ON_ERROR:
all: $(APP)

$(BUILD):
	mkdir -p "$@"

$(APP): daisy_camera.cpp preview/pace.inc light_logic.hpp light_bus.hpp light_ui.inc light_layout.inc isp_link.hpp isp_capture.inc isp_ui.inc Makefile | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CAMERA_FLAGS) $(CXXFLAGS) $(filter -I%,$(DBUS_FLAGS)) -I"$(LIBCAMERA_PREFIX)/include/libcamera" \
	    daisy_camera.cpp -L"$(LIBCAMERA_LIBDIR)" -Wl,-rpath-link,"$(LIBCAMERA_LIBDIR)" \
	    $(LDFLAGS) $(CAMERA_LIBS) $(DBUS_FLAGS) $(LDLIBS) -o "$@"

$(TEST): preview/test.cpp preview/pace.inc Makefile | $(BUILD)
	$(CXX) $(CPPFLAGS) -std=c++11 -O2 -Wall -Wextra $(CXXFLAGS) $< $(LDFLAGS) -o "$@"

check-preview: $(TEST)
	"$(TEST)"

$(BUILD)/light-test: light_test.cpp light_logic.hpp light_bus.hpp | $(BUILD)
	$(CXX) -std=c++20 -O2 -Wall -Wextra -pthread $< $(DBUS_FLAGS) -o "$@"

.PHONY: check-light
check-light: $(BUILD)/light-test
	"$<"

check: $(APP) check-preview check-light
	LD_LIBRARY_PATH="$(LIBCAMERA_LIBDIR)$${LD_LIBRARY_PATH:+:$$LD_LIBRARY_PATH}" "$(APP)" --verify-hd-conversion
