# SPDX-License-Identifier: LGPL-2.1-or-later
CXX ?= c++
CXXFLAGS ?= -O2 -Wall -Wextra
OPENCV_CFLAGS ?= -I/usr/include/opencv4
OPENCV_LIBS ?= -lopencv_features2d -lopencv_imgproc -lopencv_core

.PHONY: all check
all: exact synthetic

exact synthetic: %: %.cpp matcher.hpp
	$(CXX) $(CPPFLAGS) $(OPENCV_CFLAGS) $(CXXFLAGS) -std=c++17 -pthread $< $(LDFLAGS) $(OPENCV_LIBS) $(LDLIBS) -o $@

check: all
	bash -o pipefail -c './synthetic --emit | ./exact | ./synthetic --verify'
