# Native AArch64 GNU Make build. The host preview test also works on x86.
CXX ?= c++
LIBCAMERA_PREFIX ?= /usr
LIBCAMERA_LIBDIR ?= $(LIBCAMERA_PREFIX)/lib
BUILD ?= build
APP := $(BUILD)/daisy-camera
TEST := $(BUILD)/preview-test
CAMERA_FLAGS := -std=c++20 -O3 -mcpu=cortex-a53 -Wall -Wextra -pthread
CAMERA_LIBS := -lcamera -lcamera-base -lSDL2 -lSDL2_ttf -ljpeg -lintl

.PHONY: all check check-preview
.DELETE_ON_ERROR:
all: $(APP)

$(BUILD):
	mkdir -p "$@"

$(APP): daisy_camera.cpp preview/pace.inc Makefile | $(BUILD)
	$(CXX) $(CPPFLAGS) $(CAMERA_FLAGS) $(CXXFLAGS) -I"$(LIBCAMERA_PREFIX)/include/libcamera" \
	    daisy_camera.cpp -L"$(LIBCAMERA_LIBDIR)" -Wl,-rpath-link,"$(LIBCAMERA_LIBDIR)" \
	    $(LDFLAGS) $(CAMERA_LIBS) $(LDLIBS) -o "$@"

$(TEST): preview/test.cpp preview/pace.inc Makefile | $(BUILD)
	$(CXX) $(CPPFLAGS) -std=c++11 -O2 -Wall -Wextra $(CXXFLAGS) $< $(LDFLAGS) -o "$@"

check-preview: $(TEST)
	"$(TEST)"

check: $(APP) check-preview
	LD_LIBRARY_PATH="$(LIBCAMERA_LIBDIR)$${LD_LIBRARY_PATH:+:$$LD_LIBRARY_PATH}" "$(APP)" --verify-hd-conversion
