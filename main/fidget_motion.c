// QMI8658A, QST datasheet Rev D, sections 5 and 7. Only the two gravity
// toys borrow the accelerometer. The touch controller shares this I2C bus.
#include "fidget_motion.h"

#if defined(ESP_PLATFORM) && defined(CONFIG_DAYLIGHT_EMODOT)
#include "emodot.h"

static i2c_master_dev_handle_t imu;
static bool connect_imu(int address)
{
    i2c_master_bus_handle_t bus=emodot_i2c();
    i2c_device_config_t cfg={
        .dev_addr_length=I2C_ADDR_BIT_LEN_7, .device_address=address, .scl_speed_hz=400000
    };
    return bus && i2c_master_probe(bus,address,8)==ESP_OK &&
           i2c_master_bus_add_device(bus,&cfg,&imu)==ESP_OK;
}
static void disconnect_imu(void)
{
    i2c_master_bus_rm_device(imu);
    imu=NULL;
}
static bool read_imu(uint8_t reg,uint8_t *data,int len)
{
    return i2c_master_transmit_receive(imu,&reg,1,data,len,8)==ESP_OK;
}
static bool write_imu(uint8_t reg,uint8_t value)
{
    uint8_t pair[]={reg,value};
    return i2c_master_transmit(imu,pair,sizeof(pair),8)==ESP_OK;
}
#endif

#if (defined(ESP_PLATFORM) && defined(CONFIG_DAYLIGHT_EMODOT)) || defined(FIDGET_MOTION_TEST)
enum { WHO_AM_I=0, CTRL1=2, CTRL2=3, CTRL7=8, AX_L=0x35 };
static uint8_t ctrl1, ctrl2, ctrl7;
static bool active,missed;
static int last_x,last_y;

void fidget_motion_close(void)
{
    if (!active) return;
    write_imu(CTRL7,0);
    write_imu(CTRL2,ctrl2);
    write_imu(CTRL1,ctrl1);
    write_imu(CTRL7,ctrl7);
    disconnect_imu();
    active=false;
}

void fidget_motion_open(void)
{
    if (active) return;
    for (int address=0x6a;address<=0x6b;++address) {
        if (!connect_imu(address)) continue;
        uint8_t id;
        if (!read_imu(WHO_AM_I,&id,1) || id!=0x05 ||
            !read_imu(CTRL7,&ctrl7,1) || (ctrl7 & 3) ||
            !read_imu(CTRL1,&ctrl1,1) || !read_imu(CTRL2,&ctrl2,1)) {
            disconnect_imu();
            continue;
        }
        active=true;
        missed=false;
        last_x=last_y=0;
        // Little endian, auto-increment, ±2 g, 125 Hz. Never enable the gyro.
        if (!write_imu(CTRL1,(ctrl1 & ~0x21) | 0x40) ||
            !write_imu(CTRL2,6) || !write_imu(CTRL7,1))
            fidget_motion_close();
        return;
    }
}

static int gravity(const uint8_t *p, int prior)
{
    int raw=(int16_t)(p[0] | p[1]<<8);
    int mg=raw*1000/16384;
    if (mg>1000) mg=1000;
    if (mg<-1000) mg=-1000;
    int value=(prior*2+mg*3)/5;
    return value>-30 && value<30 ? 0 : value;
}

bool fidget_motion_sample(game_t *g)
{
    uint8_t raw[4];
    if (active && read_imu(AX_L,raw,sizeof(raw))) {
        // Board X right, Y up. Acceleration at rest opposes gravity.
        g->tilt_x=-gravity(raw,-g->tilt_x);
        g->tilt_y=gravity(raw+2,g->tilt_y);
        g->tilt=true;
        missed=false;
        int dx=g->tilt_x-last_x, dy=g->tilt_y-last_y;
        if (dx*dx+dy*dy>65*65) {
            last_x=g->tilt_x;
            last_y=g->tilt_y;
            return true;
        }
    } else if (active && !missed) {
        missed=true;
    } else {
        fidget_motion_close();
        g->tilt=false;
        g->tilt_x=g->tilt_y=0;
    }
    return false;
}
#else
void fidget_motion_open(void) {}
void fidget_motion_close(void) {}
bool fidget_motion_sample(game_t *g) { (void)g; return false; }
#endif
