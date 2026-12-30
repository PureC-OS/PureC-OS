# Подключается из src/drivers/Kbuild, сам по себе не запускается.
# Пути от src/.
obj-$(CONFIG_VMSVGA) += $(addprefix drivers/gpu/virtual/, \
	svga_drv.c svga_pci.c svga_fifo.c svga_mode.c svga_2d.c)
obj-$(CONFIG_VMSVGA_3D) += $(addprefix drivers/gpu/virtual/, \
	svga3d_drv.c svga3d_cmdbuf.c svga3d_object.c svga3d_context.c \
	svga3d_shader.c svga3d_float.c svga3d_texture.c svga3d_draw.c \
	svga3d_damage.c svga3d_screen.c)
