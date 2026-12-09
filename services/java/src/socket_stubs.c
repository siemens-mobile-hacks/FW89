/* SPDX-License-Identifier: MIT */
/*
 * The CLDC class library's socket natives (com.sun.cldc.io.j2me.socket.Protocol). The VM's
 * ROMized classes name them, but phoneME's implementations need PCSL's network module, which
 * is not built (doc/java.md): every socket fails to open until networking is ported.
 */
#include <kni.h>

jint Java_com_sun_cldc_io_j2me_socket_Protocol_open0(void) {
	KNI_ReturnInt(-1);
}

jint Java_com_sun_cldc_io_j2me_socket_Protocol_readByte(void) {
	KNI_ReturnInt(-1);
}

jint Java_com_sun_cldc_io_j2me_socket_Protocol_readBuf(void) {
	KNI_ReturnInt(-1);
}

jint Java_com_sun_cldc_io_j2me_socket_Protocol_writeByte(void) {
	KNI_ReturnInt(0);
}

jint Java_com_sun_cldc_io_j2me_socket_Protocol_writeBuf(void) {
	KNI_ReturnInt(0);
}

jint Java_com_sun_cldc_io_j2me_socket_Protocol_available0(void) {
	KNI_ReturnInt(0);
}

void Java_com_sun_cldc_io_j2me_socket_Protocol_close0(void) {
}
