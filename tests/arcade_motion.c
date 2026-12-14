#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
static uint8_t regs[256];
static bool fail;
static int connections, writes;
static bool connect_imu(int address)
{
    if (address!=0x6b) return false;
    connections++;
    return true;
}
static void disconnect_imu(void) { connections--; }
static bool read_imu(uint8_t reg,uint8_t *data,int len)
{
    if (fail) return false;
    memcpy(data,regs+reg,len);
    return true;
}
static bool write_imu(uint8_t reg,uint8_t value)
{
    writes++;
    regs[reg]=value;
    return true;
}
#define FIDGET_MOTION_TEST
#include "fidget_motion.c"

int main(void)
{
    game_t game={0};
    fidget_motion_open();
    assert(!connections && !writes);
    regs[WHO_AM_I]=5;
    regs[CTRL1]=0x21;
    regs[CTRL2]=0x04;
    regs[CTRL7]=2;
    fidget_motion_open();
    assert(!connections && !writes);
    regs[CTRL7]=0;
    fidget_motion_open();
    assert(connections==1 && regs[CTRL7]==1 && regs[CTRL1]==0x40 && regs[CTRL2]==6);
    regs[AX_L]=100;
    fidget_motion_sample(&game);
    assert(game.tilt && !game.tilt_x && !game.tilt_y);
    regs[AX_L]=0; regs[AX_L+1]=0xe0; regs[AX_L+3]=0x20;
    assert(fidget_motion_sample(&game));
    for (int i=0;i<8;i++) fidget_motion_sample(&game);
    assert(game.tilt_x>490 && game.tilt_y>490);
    assert(!fidget_motion_sample(&game));
    fail=true;
    assert(!fidget_motion_sample(&game) && game.tilt && connections==1);
    fidget_motion_sample(&game);
    assert(!game.tilt && !game.tilt_x && !game.tilt_y && !connections);
    assert(regs[CTRL1]==0x21 && regs[CTRL2]==4 && !regs[CTRL7]);
    fidget_motion_close();
    assert(!connections);
    return 0;
}
