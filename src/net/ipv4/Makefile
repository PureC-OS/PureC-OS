obj-y += $(addprefix net/ipv4/, \
	route.c af_inet.c devinet.c arp.c \
	ip_input.c ip_fragment.c ip_output.c ip_sockglue.c \
	icmp.c ping.c raw.c udp.c \
	tcp.c tcp_input.c tcp_output.c tcp_timer.c tcp_ipv4.c tcp_cong.c \
	proc.c)

obj-$(CONFIG_IP_PNP_DHCP) += net/ipv4/ipconfig.c
