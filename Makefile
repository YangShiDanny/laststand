CC      ?= gcc
WINCC   ?= x86_64-w64-mingw32-gcc
WINRL   := thirdparty/raylib-win64
MACRL   := thirdparty/raylib-macos
LINRL   := thirdparty/raylib-linux

# 平台检测：Windows(MinGW/MSYS/CYGWIN) 链接 ws2_32；Linux 用 pkg-config 的 raylib
UNAME   := $(shell uname -s 2>/dev/null)
ifneq (,$(findstring MINGW,$(UNAME))$(findstring MSYS,$(UNAME))$(findstring CYGWIN,$(UNAME))$(findstring Windows_NT,$(OS)))
  PLAT_CFLAGS :=
  PLAT_LIBS   := -lraylib -lm -lws2_32
  PLAT_NOTE   := Windows/MinGW
else
  PLAT_CFLAGS := $(shell pkg-config --cflags raylib 2>/dev/null)
  PLAT_LIBS   := $(shell pkg-config --libs raylib 2>/dev/null) -lm
  PLAT_NOTE   := Linux/POSIX
endif

CFLAGS  += -O2 -Wall $(PLAT_CFLAGS)
LDFLAGS += $(PLAT_LIBS)

# 素材：assets/*.svg 随包携带，开窗口前用 rsvg-convert 转到 assets/cache/*.png
# cache 是本地缓存，可删除；python_backup/assets/ 是 Python 版备份

all: laststand

laststand: main.c
	@echo "构建平台: $(PLAT_NOTE)"
	$(CC) $(CFLAGS) main.c -o $@ $(LDFLAGS)

# Windows x86_64 交叉编译：用随包 thirdparty/raylib-win64 的 6.2 静态库
# 产出 laststand.exe + dist_win/（含 assets、音效、raylib.dll，双击 run_win.bat 即玩）
win: main.c
	@echo "交叉编译: Windows x86_64 ($(WINCC))"
	$(WINCC) -O2 -Wall -I$(WINRL)/include main.c -o laststand.exe \
		-L$(WINRL)/lib -lraylib -static \
		-lws2_32 -lgdi32 -lwinmm -lcomdlg32 -lole32 -lshell32 -loleaut32 -limm32
	@mkdir -p dist_win/assets/cache dist_win/assets/sfx
	@cp -r assets/*.svg dist_win/assets/
	@cp -r assets/cache/*.png dist_win/assets/cache/
	@cp -r assets/sfx/*.wav dist_win/assets/sfx/
	@cp $(WINRL)/lib/raylib.dll dist_win/
	@cp laststand.exe dist_win/
	@printf '@echo off\r\nlaststand.exe assets\r\npause\r\n' > dist_win/run_win.bat
	@echo "完成: laststand.exe + dist_win/ (把 dist_win 整包拷到 Windows 即可)"

# Linux 分发包：用 $(LINRL) 预编译库，二进制 + assets + 音效 + libraylib.so + run.sh
# 未指定 LINRL 时用 pkg-config 的系统 raylib（只复制二进制，动态库交系统）
linux-dist: main.c
	@echo "构建 Linux 分发包"
	@if [ -d "$(LINRL)" ]; then \
		$(CC) -O2 -Wall -I$(LINRL)/include main.c -o laststand \
			-L$(LINRL)/lib -lraylib $(shell pkg-config --libs raylib 2>/dev/null | tr ' ' '\n' | grep -v -- '-lraylib' | tr '\n' ' ') -lm; \
	else \
		$(CC) $(CFLAGS) main.c -o laststand $(LDFLAGS); \
	fi
	@mkdir -p dist_linux/assets/cache dist_linux/assets/sfx
	@cp -r assets/*.svg dist_linux/assets/
	@cp -r assets/cache/*.png dist_linux/assets/cache/
	@cp -r assets/sfx/*.wav dist_linux/assets/sfx/
	@cp laststand dist_linux/
	@if [ -d "$(LINRL)" ]; then cp $(LINRL)/lib/libraylib.so* dist_linux/; fi
	@printf '#!/bin/sh\ncd "$$(dirname "$$0")"\nexport LD_LIBRARY_PATH=.:$$LD_LIBRARY_PATH\nexec ./laststand "$$@"\n' > dist_linux/run.sh
	@chmod +x dist_linux/run.sh
	@echo "完成: dist_linux/ (run.sh 启动)"

# macOS 分发包：用 $(MACRL) 预编译静态库，单文件二进制 + assets + 音效
# 架构由 $(MAC_ARCH) 决定：arm64 构建（macos-latest）不传，x86_64 构建传 -arch x86_64
MAC_FRAMEWORKS := -framework Cocoa -framework OpenGL -framework IOKit \
	-framework CoreFoundation -framework CoreVideo \
	-framework AudioToolbox -framework GameController \
	-framework ForceFeedback -framework QuartzCore -framework Metal

mac-dist: main.c
	@echo "构建 macOS 分发包 (clang, 本机架构)"
	clang $(MAC_ARCH) -O2 -Wall -I$(MACRL)/include main.c -o laststand_mac \
		$(MACRL)/lib/libraylib.a $(MAC_FRAMEWORKS) -lm
	@mkdir -p dist_macos/assets/cache dist_macos/assets/sfx
	@cp -r assets/*.svg dist_macos/assets/
	@cp -r assets/cache/*.png dist_macos/assets/cache/
	@cp -r assets/sfx/*.wav dist_macos/assets/sfx/
	@cp laststand_mac dist_macos/laststand
	@printf '#!/bin/sh\ncd "$$(dirname "$$0")"\nexec ./laststand "$$@"\n' > dist_macos/run.sh
	@chmod +x dist_macos/run.sh
	@echo "完成: dist_macos/ (run.sh 启动)"

# x86_64 macOS 分发包（Intel Mac）：在 macos-13 runner 上显式 -arch x86_64 构建
mac-dist-x86: main.c
	@echo "构建 macOS 分发包 (clang, x86_64 Intel)"
	clang -arch x86_64 -O2 -Wall -I$(MACRL)/include main.c -o laststand_mac_x86 \
		$(MACRL)/lib/libraylib.a $(MAC_FRAMEWORKS) -lm
	@mkdir -p dist_macos_x86/assets/cache dist_macos_x86/assets/sfx
	@cp -r assets/*.svg dist_macos_x86/assets/
	@cp -r assets/cache/*.png dist_macos_x86/assets/cache/
	@cp -r assets/sfx/*.wav dist_macos_x86/assets/sfx/
	@cp laststand_mac_x86 dist_macos_x86/laststand
	@printf '#!/bin/sh\ncd "$$(dirname "$$0")"\nexec ./laststand "$$@"\n' > dist_macos_x86/run.sh
	@chmod +x dist_macos_x86/run.sh
	@echo "完成: dist_macos_x86/ (run.sh 启动)"

# 只预生成缓存，不开窗口
precache: laststand
	@./laststand --prepare

# 验收截图（需要 X display）
acc: laststand
	@./laststand --selfcheck
	@./laststand --shot shot.png --frames 30
	@./laststand --shot shot_fx.png --frames 11 --demo
	@./laststand --shot shot_dial.png --frames 6 --demo --weapon 0 --reload
	@./laststand --shot shot_battery.png --frames 11 --demo --weapon 1
	@./laststand --shot shot_walk.png --frames 48 --walk
	@./laststand --shot shot_ads.png --frames 40 --demo --ads --aim 760 70
	@./laststand --bigshot shot_wide.png
	@echo "验收截图: shot.png / shot_fx.png / shot_dial.png / shot_battery.png / shot_walk.png / shot_ads.png(开镜) / shot_wide.png(1920x1080)"

# 多实例联机验收：两个实例进同一房间，应互相发现（peers=1），无需大厅
nettest: laststand
	@./laststand --room 9 --netstat 3 > /tmp/laststand_net1.log 2>&1 & \
	 P1=$$!; sleep 0.4; \
	 ./laststand --room 9 --netstat 3 > /tmp/laststand_net2.log 2>&1 & \
	 P2=$$!; wait $$P1; wait $$P2; \
	 echo "--- 实例1 ---"; grep '\[netstat\]' /tmp/laststand_net1.log; \
	 echo "--- 实例2 ---"; grep '\[netstat\]' /tmp/laststand_net2.log; \
	 grep -q 'peers=1' /tmp/laststand_net1.log && \
	 grep -q 'peers=1' /tmp/laststand_net2.log && \
	 echo "nettest PASS" || { echo "nettest FAIL"; exit 1; }

clean:
	rm -f laststand laststand.exe laststand_mac laststand_mac_x86 *.png.bak
	rm -f assets/cache/*.png
	rmdir assets/cache 2>/dev/null || true

.PHONY: all precache acc nettest win linux-dist mac-dist mac-dist-x86 clean
