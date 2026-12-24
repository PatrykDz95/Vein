// Full-duplex SPI needs buffer addresses inside struct spi_ioc_transfer, which safe Blood
// cannot write; this shim fills the struct and makes the call. It includes no system headers:
// a fetched package may not read headers outside its own folder (cross builds refuse them), so
// the struct and request number are copied from include/uapi/linux/spi/spidev.h.
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef __SIZE_TYPE__ size_t;

struct spi_ioc_transfer {
    u64 tx_buf;
    u64 rx_buf;
    u32 len;
    u32 speed_hz;
    u16 delay_usecs;
    u8 bits_per_word;
    u8 cs_change;
    u8 tx_nbits;
    u8 rx_nbits;
    u8 word_delay_usecs;
    u8 pad;
};

_Static_assert(sizeof(struct spi_ioc_transfer) == 32, "spi_ioc_transfer is 32 bytes");

// _IOW('k', 0, char[32]) for one transfer: SPI_IOC_MESSAGE(1).
#define VEIN_SPI_IOC_MESSAGE_1 0x40206b00UL

extern int ioctl(int fd, unsigned long request, ...);

int blood_vein_spi_transfer(int fd, const u8 *tx, size_t tx_len, u8 *rx, size_t rx_len,
                            u32 speed_hz, u8 bits) {
    struct spi_ioc_transfer t = {0};
    size_t n = tx_len < rx_len ? tx_len : rx_len;
    t.tx_buf = (u64)(__UINTPTR_TYPE__)tx;
    t.rx_buf = (u64)(__UINTPTR_TYPE__)rx;
    t.len = (u32)n;
    t.speed_hz = speed_hz;
    t.bits_per_word = bits;
    return ioctl(fd, VEIN_SPI_IOC_MESSAGE_1, &t);
}

// _IOW('k', 1, __u8), _IOW('k', 3, __u8), _IOW('k', 4, __u32) from spidev.h.
#define VEIN_SPI_IOC_WR_MODE 0x40016b01UL
#define VEIN_SPI_IOC_WR_BITS_PER_WORD 0x40016b03UL
#define VEIN_SPI_IOC_WR_MAX_SPEED_HZ 0x40046b04UL

// Sets the clock mode (0-3), word size and top speed; these take pointers, hence the shim.
int blood_vein_spi_setup(int fd, u8 mode, u8 bits, u32 speed_hz) {
    if (ioctl(fd, VEIN_SPI_IOC_WR_MODE, &mode) < 0) return -1;
    if (ioctl(fd, VEIN_SPI_IOC_WR_BITS_PER_WORD, &bits) < 0) return -1;
    return ioctl(fd, VEIN_SPI_IOC_WR_MAX_SPEED_HZ, &speed_hz);
}
