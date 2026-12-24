// I2C transactions through I2C_RDWR: struct i2c_msg holds a buffer address, which safe Blood
// cannot write, so this shim builds the messages and makes the call. No system headers, for the
// same reason as spi_shim.c; the layouts come from include/uapi/linux/i2c.h and i2c-dev.h.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef __SIZE_TYPE__ size_t;

struct i2c_msg {
    u16 addr;
    u16 flags;
    u16 len;
    u8 *buf;
};

struct i2c_rdwr_ioctl_data {
    struct i2c_msg *msgs;
    u32 nmsgs;
};

_Static_assert(sizeof(void *) != 8 || sizeof(struct i2c_msg) == 16, "i2c_msg is 16 bytes on 64-bit");

#define VEIN_I2C_RDWR 0x0707UL
#define VEIN_I2C_M_RD 0x0001
#define VEIN_EINVAL 22

extern int ioctl(int fd, unsigned long request, ...);
extern int *__errno_location(void);

// Writes tx (if any), then reads rx (if any) with a repeated start, as one transaction.
int blood_vein_i2c_transfer(int fd, u16 addr, const u8 *tx, size_t tx_len, u8 *rx, size_t rx_len) {
    struct i2c_msg msgs[2];
    u32 n = 0;
    if (tx_len > 0xFFFF || rx_len > 0xFFFF || (tx_len == 0 && rx_len == 0)) {
        *__errno_location() = VEIN_EINVAL;
        return -1;
    }
    if (tx_len > 0) {
        msgs[n].addr = addr;
        msgs[n].flags = 0;
        msgs[n].len = (u16)tx_len;
        msgs[n].buf = (u8 *)tx;
        n++;
    }
    if (rx_len > 0) {
        msgs[n].addr = addr;
        msgs[n].flags = VEIN_I2C_M_RD;
        msgs[n].len = (u16)rx_len;
        msgs[n].buf = rx;
        n++;
    }
    struct i2c_rdwr_ioctl_data data = {msgs, n};
    return ioctl(fd, VEIN_I2C_RDWR, &data);
}
