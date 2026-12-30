# Подключается из src/drivers/Kbuild, сам по себе не запускается.
# Пути от src/.
obj-y += $(addprefix drivers/input/keyboard/, \
	keyboard.c keyboard_text.c atkbd_keymap.c)
obj-$(CONFIG_KEYBOARD_ATKBD) += drivers/input/keyboard/atkbd.c
