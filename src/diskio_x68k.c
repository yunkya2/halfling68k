/* FatFs disk I/O driver for X68000 2HD floppy via IOCS.
 *
 * IOCS _B_READ (0x46) / _B_WRITE (0x45):
 *   D1 = pda * 256 + mode   (pda $90-$93 = FD0-FD3,
 *                            mode bit6=MFM, bit5=retry, bit4=seek)
 *   D2 = (N<<24)|(cyl<<16)|(head<<8)|sector   (N=3 for 1024B, sector 1-8)
 *   D3 = byte count
 *   A1 = buffer
 *   return D0 = ST0<<24|ST1<<16|ST2<<8|C; success when ST0 IC bits (31-30) are 0.
 *
 * Drive 0 (A:) is the boot drive, drive 1 (B:) is the other floppy.
 */
#include "../fatfs/ff.h"
#include "../fatfs/diskio.h"


#define SECTOR_SIZE    1024
#define TOTAL_SECTORS    1232        /* 77 cyl * 2 head * 8 sec */

/* Drive letters are fixed to the physical drives, as in
 * Human68k: A: is FD0 and B: is FD1, whichever drive the
 * system was booted from. */
static int pda_of(BYTE pdrv)
{
    return pdrv == 0 ? 0x90 : 0x91;
}

static int iocs_disk(int fn, int pda_mode, int pos, int size, void *buf)
{
    register int _d0 __asm__("d0") = fn;
    register int _d1 __asm__("d1") = pda_mode;
    register int _d2 __asm__("d2") = pos;
    register int _d3 __asm__("d3") = size;
    register void *_a1 __asm__("a1") = buf;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1), "+d"(_d2), "+d"(_d3),
                   "+a"(_a1)
                 :
                 : "cc", "memory");
    return _d0;
}

static DRESULT rw_sectors(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count,
              int write)
{
    int pda_mode = (pda_of(pdrv) << 8) | 0x70;
    UINT i;

    if (pdrv >= 2)
        return RES_PARERR;
    /* Read/write a whole track remainder in one IOCS call:
     * one call per sector can miss the next sector header on
     * real hardware and cost a full revolution each time. */
    for (i = 0; i < count; ) {
        LBA_t lba = sector + i;
        int cyl = (int)(lba >> 4);
        int head = (int)((lba >> 3) & 1);
        int sec = (int)(lba & 7) + 1;
        UINT chunk = 8 - (UINT)(lba & 7);
        int pos, ret;
        if (chunk > count - i)
            chunk = count - i;
        pos = (3 << 24) | (cyl << 16) | (head << 8) | sec;
        ret = iocs_disk(write ? 0x45 : 0x46, pda_mode, pos,
                (int)chunk * SECTOR_SIZE, buff + i * SECTOR_SIZE);
        if (ret & 0xC0000000)
            return RES_ERROR;
        i += chunk;
    }
    return RES_OK;
}

DSTATUS disk_status(BYTE pdrv)
{
    return pdrv < 2 ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    return pdrv < 2 ? 0 : STA_NOINIT;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    return rw_sectors(pdrv, buff, sector, count, 0);
}

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    return rw_sectors(pdrv, (BYTE *)buff, sector, count, 1);
}

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv >= 2)
        return RES_PARERR;
    switch (cmd) {
    case CTRL_SYNC:
        return RES_OK;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = TOTAL_SECTORS;
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = SECTOR_SIZE;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = 1;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

/* Timestamp for FatFs from the IOCS RTC.
 * _DATEGET/_TIMEGET return BCD; _DATEBIN/_TIMEBIN convert to the
 * packed binary form (same layout as FAT date/time fields). */
static int iocs0(int fn)
{
    register int _d0 __asm__("d0") = fn;
    __asm__ __volatile__("trap #15" : "+d"(_d0) : : "cc", "memory");
    return _d0;
}

static int iocs1(int fn, int d1)
{
    register int _d0 __asm__("d0") = fn;
    register int _d1 __asm__("d1") = d1;
    __asm__ __volatile__("trap #15"
                 : "+d"(_d0), "+d"(_d1)
                 :
                 : "cc", "memory");
    return _d0;
}

DWORD get_fattime(void)
{
    /* _DATEBIN: wwwwyyyy yyyyyyyy mmmmmmmm dddddddd
     * _TIMEBIN: 00000000 hhhhhhhh mmmmmmmm ssssssss */
    int date = iocs1(0x55, iocs0(0x54));    /* _DATEBIN(_DATEGET) */
    int time = iocs1(0x57, iocs0(0x56));    /* _TIMEBIN(_TIMEGET) */
    int year = ((date >> 16) & 0xFFF) - 1980;
    int mon = (date >> 8) & 0xFF;
    int day = date & 0xFF;
    int hour = (time >> 16) & 0xFF;
    int min = (time >> 8) & 0xFF;
    int sec = time & 0xFF;

    if (mon < 1 || mon > 12 || day < 1 || day > 31 ||
        year < 0 || year > 127)
        return ((DWORD)(2026 - 1980) << 25) | (12 << 21) | (12 << 16);
    return ((DWORD)year << 25) | ((DWORD)mon << 21) | ((DWORD)day << 16)
        | ((DWORD)hour << 11) | ((DWORD)min << 5) | (DWORD)(sec / 2);
}
