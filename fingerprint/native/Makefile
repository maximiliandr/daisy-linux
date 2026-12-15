# SPDX-License-Identifier: LGPL-2.1-or-later
CXXFLAGS ?= -O3 -mcpu=cortex-a53
OPENCV_CFLAGS ?= -I/usr/include/opencv4
OPENCV_LIBS ?= -lopencv_features2d -lopencv_imgproc -lopencv_core
COMMON_HEADERS = sigfm.h img-info.hpp binary.hpp

.PHONY: all
all: exact stream

exact: exact.cpp pinned.cpp sigfm.cpp $(COMMON_HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -pthread $(OPENCV_CFLAGS) exact.cpp sigfm.cpp $(LDFLAGS) $(OPENCV_LIBS) -o $@

stream: stream.cpp sigfm.cpp daisy-template.cpp daisy-template.h ../driver/daisy_goodix_abi.h $(COMMON_HEADERS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -std=c++17 -pthread $(OPENCV_CFLAGS) -I../driver stream.cpp sigfm.cpp daisy-template.cpp $(LDFLAGS) $(OPENCV_LIBS) -o $@
