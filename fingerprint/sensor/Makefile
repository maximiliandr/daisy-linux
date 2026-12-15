# SPDX-License-Identifier: LGPL-2.1-or-later
CXX ?= c++
CXXFLAGS ?= -O2 -Wall -Wextra
SIGFM ?= ../sigfm
OPENCV_CFLAGS ?= -I/usr/include/opencv4
OPENCV_LIBS ?= -lopencv_features2d -lopencv_imgproc -lopencv_core

stability.so: stability.cpp $(SIGFM)/matcher.hpp
	$(CXX) $(CPPFLAGS) -I$(SIGFM) $(OPENCV_CFLAGS) $(CXXFLAGS) -std=c++17 -fPIC -shared -pthread $< $(LDFLAGS) -Wl,-z,defs $(OPENCV_LIBS) $(LDLIBS) -o $@

.PHONY: check
check: stability.so
	python3 -I -B test_sensor.py -v
