SDK ?= $(CURDIR)/ps4-payload-sdk
CC := $(SDK)/bin/orbis-clang
CXX := $(SDK)/bin/orbis-clang++
LINKER := $(SDK)/target/lib/main.script

ARCH_FLAGS := -mavx -mf16c -mno-avx2 -mno-fma -mno-bmi -mno-bmi2 \
	-DGGML_USE_CPU \
	-DGGML_USE_LLAMAFILE=0

COMMON_FLAGS := -O3 -DNDEBUG $(ARCH_FLAGS) \
	-I$(SDK)/target/include

CFLAGS := $(COMMON_FLAGS) -std=c11
CXXFLAGS := $(COMMON_FLAGS) -std=c++17

LDFLAGS := -T $(LINKER) -L$(SDK)/target/lib \
	-Wl,--start-group -lllama -lggml -lggml-cpu -lggml-base -Wl,--end-group \
	-lSceLibcInternal -lSceNet -lSceSystemService -lSceAppInstUtil -lpthread -lkernel

TARGET := ps4-llama.elf

APP_C_SRCS := $(wildcard orbis_shims.c src/orbis_shims.c)
APP_CPP_SRCS := main.cpp

OBJS := $(APP_C_SRCS:.c=.c.o) $(APP_CPP_SRCS:.cpp=.cpp.o)

all: $(TARGET)

index_html.h: index.html
	xxd -i index.html > index_html.h

main.cpp.o: main.cpp index_html.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

%.c.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

%.cpp.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(TARGET): $(OBJS)
	$(CXX) $(OBJS) -o $@ $(LDFLAGS)

clean:
	rm -f $(OBJS) index_html.h $(TARGET)

.PHONY: all clean
