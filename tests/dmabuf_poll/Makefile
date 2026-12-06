KMOD=	adl_poll_test
SRCS=	adl_poll_test.c device_if.h bus_if.h vnode_if.h

.include <bsd.kmod.mk>
.include "${DRMSRC}/linuxkpi_version.mk"
.include "${DRMSRC}/compiler_flags.mk"
CFLAGS+= -I${DRMSRC}/linuxkpi/gplv2/include -I${DRMSRC}/linuxkpi/bsd/include
CFLAGS+= -I${SYSDIR}/compat/linuxkpi/common/include -I${SYSDIR}/compat/linuxkpi/dummy/include
# The imported LinuxKPI iosys-map.h performs arithmetic on void pointers.
CWARNFLAGS.adl_poll_test.c+= -Wno-pointer-arith
