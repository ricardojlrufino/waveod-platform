# make -C sim     (uses waveOD's and the GP-150's trees: WAVEOD_DIR and GP150_DIR, else ../../../waveod and
#                  ../../../waveod-gp150; the GP-150's configured: its build/host/generated)
WAVEOD_DIR ?= $(abspath ../../../waveod)
GP150_DIR ?= $(abspath ../../../waveod-gp150)
LVGL := ../.pio/libdeps/wt32-sc01/lvgl
# BOX=1: o painel como na wavebox (roteamento e blocos repetidos)
OUT := build$(if $(BOX),-box)
FW := $(addprefix $(GP150_DIR)/src/,ui/gp150/gp_app.c ui/gp150/gp_presets.c board/gp150/bt_suite.c engine/gp150/vfx.c) \
      $(addprefix $(WAVEOD_DIR)/src/,model/route.c model/route_prog.c ui/i18n.c ui/i18n_msgs.c fw/preset_format.c \
      fw/preset_default.c fw/preset_controls.c fw/wv_store.c fw/wv_preset.c fw/crc32.c host/png.c)
HERE := ../src/icon_wifi.c ../src/icon_gear.c fx.c sim.cpp ../src/pedal.c ../src/catalog.c ../src/icons.c ../src/boot_logo.c ../src/ui.cpp ../src/ui_shop.cpp ../src/ui_box.cpp ../src/ui_settings.cpp ../src/ui_log.cpp box_sim.cpp vnc_sim.cpp ../src/vfx.cpp ../src/cover.cpp $(wildcard ../lib/libwebp/src/*/*.c) net_sim.cpp $(wildcard ../src/fonts/*.c)
SRC := $(abspath $(HERE)) $(FW) $(abspath $(shell find $(LVGL)/src -name '*.c'))
OBJ := $(addprefix $(OUT),$(addsuffix .o,$(SRC)))
FLAGS := -DHAVE_CONFIG_H -I../lib/libwebp -I../lib/libwebp/src -g -O1 -fsanitize=address,undefined -I../include -I$(LVGL) -I../.pio/libdeps/wt32-sc01/ArduinoJson/src -DLV_CONF_INCLUDE_SIMPLE -DWAVEOD_HOST -DPANEL_VERSION=\"$(shell cat $(WAVEOD_DIR)/VERSION)\" $(if $(BOX),-DPEDAL_UART) \
         -I$(GP150_DIR)/src -I$(WAVEOD_DIR)/src -I$(GP150_DIR)/build/host/generated -DFLASH_WV_STORE=0xd00000u -DFLASH_WV_STORE_SIZE=0x80000u
$(OUT)/sim: $(OBJ)
	g++ -fsanitize=address,undefined -o $@ $^ -lm
$(OUT)/%.c.o: /%.c
	@mkdir -p $(dir $@)
	gcc -std=gnu11 $(FLAGS) -MMD -c $< -o $@
$(OUT)/%.cpp.o: /%.cpp
	@mkdir -p $(dir $@)
	g++ -std=gnu++17 -Wall $(FLAGS) -MMD -c $< -o $@
-include $(OBJ:.o=.d)
