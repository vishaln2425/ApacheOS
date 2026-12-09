/*
 * Minimal native Linux WMT initializer for MediaTek MT6739/MT8765 (TB-7305X)
 * Replaces Android Bionic wmt_loader + wmt_launcher with zero Android dependencies.
 */
#include <dirent.h>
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
#define WMT_IOCTL_SET_PATCH_NAME      _IOW(WMT_IOC_MAGIC, 4, char*)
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
    int stp_mode = (argc > 2) ? (int)strtol(argv[2], NULL, 0) : 0x23; /* BTIF full (3) | FM mode 2 (comm I/F) */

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

    if (ioctl(fd, 0x4004a00du, 0x6739) < 0) {
        perror("WMT_IOCTL_WMT_TELL_CHIPID");
    } else {
        printf("wmt_init: TELL_CHIPID=0x6739 OK\n");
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

    /* Scan /vendor/firmware for all ROMv2_lm_patch_*_hdr.bin (or *_patch*) files */
    const char *fw_dir = "/vendor/firmware";
    DIR *dir = opendir(fw_dir);
    int sent_num = 0;
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (!strstr(ent->d_name, "ROMv2_lm_patch")) continue;
            char full[512];
            snprintf(full, sizeof(full), "%s/%s", fw_dir, ent->d_name);
            int pfd = open(full, O_RDONLY);
            if (pfd < 0) continue;
            uint8_t hdr[32];
            ssize_t r = read(pfd, hdr, sizeof(hdr));
            close(pfd);
            if (r < 32) continue;

            uint32_t add_len = (uint32_t)0x00 |
                               ((uint32_t)hdr[0x19] << 8) |
                               ((uint32_t)hdr[0x1a] << 16) |
                               ((uint32_t)hdr[0x1b] << 24);
            uint32_t pnum = (hdr[0x18] >> 4) & 0xf;
            uint32_t pseq = hdr[0x18] & 0xf;

            if (!sent_num && pnum > 0) {
                ioctl(fd, 0x4004a00eu, pnum);
                printf("wmt_init: SET_PATCH_NUM=%u\n", pnum);
                sent_num = 1;
            }
            memset(&pinfo, 0, sizeof(pinfo));
            pinfo.dowloadSeq = pseq;
            pinfo.add_len = add_len;
            snprintf(pinfo.name, sizeof(pinfo.name), "%s", ent->d_name);
            if (ioctl(fd, 0x4004a00fu, &pinfo) < 0) {
                perror("WMT_IOCTL_SET_PATCH_INFO");
            } else {
                printf("wmt_init: SET_PATCH_INFO seq=%u add_len=0x%08x name=%s OK\n",
                       pinfo.dowloadSeq, pinfo.add_len, pinfo.name);
            }
        }
        closedir(dir);
    }

    if (ioctl(fd, WMT_IOCTL_SET_STP_MODE, stp_mode) < 0) {
        perror("WMT_IOCTL_SET_STP_MODE");
    } else {
        printf("wmt_init: SET_STP_MODE=0x%x OK\n", stp_mode);
    }
    fflush(stdout);

    /* Keep /dev/stpwmt open & service kernel events */
    char buf[512];
    while (1) {
        memset(buf, 0, sizeof(buf));
        ssize_t n = read(fd, buf, sizeof(buf) - 1);
        if (n > 0) {
            printf("wmt_init: cmd(%zd): '%s'\n", n, buf);
            fflush(stdout);
            write(fd, "ok", 2);
        } else {
            usleep(50000);
        }
    }
    return 0;
}
