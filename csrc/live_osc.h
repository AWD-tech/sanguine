// Opt-in, send-only OSC 1.0. Called by the panel timer, never Core Audio.
#pragma once
#include "live_api.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int live_osc_open(const char *address,int port) {
    struct sockaddr_in target={.sin_family=AF_INET,.sin_len=sizeof target};
    if (!address || inet_pton(AF_INET,address,&target.sin_addr)!=1 || port<1 || port>65535) return -1;
    uint32_t host=ntohl(target.sin_addr.s_addr);
    if (host<0x01000000 || host>=0xe0000000) return -1;
    target.sin_port=htons((uint16_t)port);
    int fd=socket(AF_INET,SOCK_DGRAM,0);
    if (fd<0) return -1;
    if (fcntl(fd,F_SETFL,O_NONBLOCK)<0 || fcntl(fd,F_SETFD,FD_CLOEXEC)<0 ||
        connect(fd,(const struct sockaddr *)&target,sizeof target)<0) {
        close(fd);
        return -1;
    }
    return fd;
}

static int live_osc_send(int fd,LiveSnapshot s) {
    const char *names[]={"/sanguine/bpm","/sanguine/beat","/sanguine/phase",
        "/sanguine/deck","/sanguine/crossfader","/sanguine/level","/sanguine/looper","/sanguine/section"};
    float beat=s.bar*4;
    const float values[]={s.bpm,s.step<0?0:(s.step/4+1),beat-(int)beat,
        s.source,s.crossfader,s.level,s.running,s.section};
    // Each message contains one network-order float. The bundle's timetag
    // of 1 means immediate. The only data transmitted is listed above.
    unsigned char buf[512]="#bundle";
    buf[15]=1;
    size_t at=16;
    for (size_t i=0;i<sizeof values/sizeof values[0];i++) {
        size_t n=(strlen(names[i])+4)&~(size_t)3;
        if (at+n+12>sizeof buf) return 0;
        uint32_t length=htonl((uint32_t)n+8),bits;
        memcpy(buf+at,&length,4);
        memcpy(buf+at+4,names[i],strlen(names[i]));
        memcpy(buf+at+4+n,",f",2);
        memcpy(&bits,&values[i],4);
        bits=htonl(bits);
        memcpy(buf+at+8+n,&bits,4);
        at+=n+12;
    }
    return send(fd,buf,at,0)==(ssize_t)at;
}
