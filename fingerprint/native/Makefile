# SPDX-License-Identifier: LGPL-2.1-or-later
CXXFLAGS ?= -O3 -mcpu=cortex-a53
OPENCV_CFLAGS ?= -I/usr/include/opencv4
OPENCV_LIBS ?= -lopencv_features2d -lopencv_imgproc -lopencv_core
COMMON_HEADERS = sigfm.h img-info.hpp binary.hpp
SIGFM_INPUT = sigfm.cpp
TEMPLATE_INPUT = daisy-template.cpp
ifneq ($(FPRINT_BUILD),)
driver_objects := $(FPRINT_BUILD)/libfprint/libfprint-drivers.a.p
SIGFM_INPUT = $(driver_objects)/drivers_daisy-live_sigfm.cpp.o
TEMPLATE_INPUT = $(driver_objects)/drivers_daisy-live_daisy-template.cpp.o
endif

.PHONY: all
all: exact stream

exact: exact.cpp pinned.cpp $(SIGFM_INPUT) $(COMMON_HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -pthread $(OPENCV_CFLAGS) exact.cpp $(SIGFM_INPUT) $(LDFLAGS) $(OPENCV_LIBS) -o $@

stream: stream.cpp $(SIGFM_INPUT) $(TEMPLATE_INPUT) daisy-template.h ../driver/daisy_goodix_abi.h $(COMMON_HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -pthread $(OPENCV_CFLAGS) -I../driver stream.cpp $(SIGFM_INPUT) $(TEMPLATE_INPUT) $(LDFLAGS) $(OPENCV_LIBS) -o $@
