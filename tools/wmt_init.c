/*
 * Minimal native Linux WMT initializer for MediaTek MT6739/MT8765 (TB-7305X)
 * Replaces Android Bionic wmt_loader + wmt_launcher with zero Android dependencies.
 */
#include <errno.h>
#include <fcntl.h>
#include <linux/ioctl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define WMT_IOC_MAGIC 0xa0
#define WMT_IOCTL_SET_PATCH_NAME      _IOW(WMT_IOC_MAGIC, 7, char*)
#define WMT_IOCTL_SET_STP_MODE        _IOW(WMT_IOC_MAGIC, 5, int)
#define WMT_IOCTL_FUNC_ONOFF_CTRL     _IOW(WMT_IOC_MAGIC, 6, int)
#define WMT_IOCTL_LPBK_POWER_CTRL     _IOW(WMT_IOC_MAGIC, 7, int)
#define WMT_IOCTL_WMT_QUERY_CHIPID    _IOR(WMT_IOC_MAGIC, 12, int)
#define WMT_IOCTL_WMT_TELL_CHIPID     _IOW(WMT_IOC_MAGIC, 13, int)
#define WMT_IOCTL_SET_PATCH_INFO      _IOW(WMT_IOC_MAGIC, 14, void*)

/* /dev/wmtdetect ioctls ('w' = 0x77, observed from TB-7305X stock wmt_loader dmesg) */
#define COMBO_IOCTL_GET_SOC_CHIP_ID   0x80047703u
#define COMBO_IOCTL_SET_CHIP_ID       0x40047701u
#define COMBO_IOCTL_EXT_CHIP_PWR_ON   0x80047706u
#define COMBO_IOCTL_GET_CHIP_ID_EXIST 0x80047705u
#define COMBO_IOCTL_WMT_INIT          0x80047704u

int main(int argc, char **argv) {
    const char *patch_path = (argc > 1) ? argv[1] : "/vendor/firmware/ROMv2_lm_patch_1_1_hdr.bin";
    int stp_mode = (argc > 2) ? atoi(argv[2]) : 0x33; /* BTIF full + FM */

    /* 1. Trigger WMT SOC detection if /dev/stpwmt doesn't exist yet */
    if (access("/dev/stpwmt", F_OK) != 0) {
        int dfd = open("/dev/wmtdetect", O_RDWR);
        if (dfd >= 0) {
            int chip = 0x6739;
            ioctl(dfd, COMBO_IOCTL_EXT_CHIP_PWR_ON, 28);
            ioctl(dfd, COMBO_IOCTL_GET_SOC_CHIP_ID, 0);
            ioctl(dfd, COMBO_IOCTL_SET_CHIP_ID, chip);
            ioctl(dfd, COMBO_IOCTL_GET_CHIP_ID_EXIST, chip);
            ioctl(dfd, COMBO_IOCTL_WMT_INIT, chip);
            close(dfd);
            system("mdev -s");
            sleep(1);
        } else {
            perror("open /dev/wmtdetect");
        }
    }

    /* 2. Open /dev/stpwmt and configure STP mode + patch path */
    int fd = open("/dev/stpwmt", O_RDWR | O_NOCTTY);
    if (fd < 0) {
        perror("open /dev/stpwmt");
        return 1;
    }

    int chipid = 0;
    if (ioctl(fd, WMT_IOCTL_WMT_QUERY_CHIPID, &chipid) == 0) {
        printf("wmt_init: stpwmt chipid=0x%x\n", chipid);
    } else {
        perror("WMT_IOCTL_WMT_QUERY_CHIPID");
    }

    char cfgbuf[256];
    memset(cfgbuf, 0, sizeof(cfgbuf));
    snprintf(cfgbuf, sizeof(cfgbuf), "/vendor/firmware/WMT_SOC.cfg");
    if (ioctl(fd, 0xc004a015u, cfgbuf) < 0) {
        perror("WMT_IOCTL_CFG_NAME(0xc004a015)");
    } else {
        printf("wmt_init: CFG_NAME OK\n");
    }

    char pbuf[256];
    memset(pbuf, 0, sizeof(pbuf));
    snprintf(pbuf, sizeof(pbuf), "%s", patch_path);
    if (ioctl(fd, WMT_IOCTL_SET_PATCH_NAME, pbuf) < 0) {
        perror("WMT_IOCTL_SET_PATCH_NAME");
    } else {
        printf("wmt_init: SET_PATCH_NAME=%s OK\n", pbuf);
    }

    struct {
        uint32_t dowloadSeq;
        uint32_t add_len;
        char name[256];
    } pinfo;
    memset(&pinfo, 0, sizeof(pinfo));
    pinfo.dowloadSeq = 1;
    pinfo.add_len = 0;
    const char *base = strrchr(patch_path, '/');
    snprintf(pinfo.name, sizeof(pinfo.name), "%s", base ? base + 1 : patch_path);

    struct {
        uint32_t type;
        uint32_t add_len;
        char name[256];
    } rinfo;
    memset(&rinfo, 0, sizeof(rinfo));
    rinfo.type = 1;
    rinfo.add_len = 0xf00a0021u;
    snprintf(rinfo.name, sizeof(rinfo.name), "%s", patch_path);
    ioctl(fd, 0x4004a00eu, 1);
    ioctl(fd, 0x4004a00fu, &pinfo);
    ioctl(fd, 0x4004a01fu, &rinfo);

    if (ioctl(fd, WMT_IOCTL_SET_STP_MODE, stp_mode) < 0) {
        perror("WMT_IOCTL_SET_STP_MODE");
    } else {
        printf("wmt_init: SET_STP_MODE=0x%x OK\n", stp_mode);
    }
    ioctl(fd, 0x4004a00du, 0);
    fflush(stdout);

    /* Keep /dev/stpwmt open & service kernel events */
    char buf[512];
    while (1) {
        memset(buf, 0, sizeof(buf));
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n > 0) {
            printf("wmt_init: cmd(%zd): '%s'\n", n, buf);
            fflush(stdout);
            if (strstr(buf, "srh_patch") || strstr(buf, "srh_rom_patch")) {
                if (ioctl(fd, 0x4004a01fu, &rinfo) < 0) {
                    perror("WMT_IOCTL_SET_ROM_PATCH_INFO");
                } else {
                    printf("wmt_init: SET_ROM_PATCH_INFO(%u, %s) OK\n", rinfo.type, rinfo.name);
                }
                ioctl(fd, 0x4004a00eu, 1);
                fflush(stdout);
            }
            write(fd, "ok", 2);
        } else {
            usleep(50000);
        }
    }
    return 0;
}
