#include <assert.h>
#include <elf.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/os/task.h"
#include "../include/os/batch.h"

#define IMAGE_FILE "./image"
#define ARGS "[--extended] [--vm] <bootblock> <executable-file> ..."

#define APP_INFO_OFFSET_LOC BOOT_INFO_APPINFO_OFFSET_OFFSET
#define APP_INFO_SIZE_LOC   BOOT_INFO_APPINFO_SIZE_OFFSET
#define OS_SIZE_LOC         BOOT_INFO_OS_SIZE_OFFSET
#define TASK_NUM_LOC        BOOT_INFO_TASKNUM_OFFSET

static task_info_t taskinfo[TASK_MAXNUM];

/* structure to store command line options */
static struct {
    int vm;
    int extended;
} options;

/* prototypes of local functions */
static void create_image(int nfiles, char *files[]);
static void error(char *fmt, ...);
static void read_ehdr(Elf64_Ehdr *ehdr, FILE *fp);
static void read_phdr(Elf64_Phdr *phdr, FILE *fp, int ph, Elf64_Ehdr ehdr);
static uint64_t get_entrypoint(Elf64_Ehdr ehdr);
static uint32_t get_filesz(Elf64_Phdr phdr);
static uint32_t get_memsz(Elf64_Phdr phdr);
static void write_segment(Elf64_Phdr phdr, FILE *fp, FILE *img, int *phyaddr);
static void write_padding(FILE *img, int *phyaddr, int new_phyaddr);
static void write_img_info(int nbytes_kernel, short tasknum,
                           uint32_t appinfo_offset, uint32_t appinfo_size,
                           uint32_t batch_offset, uint32_t batch_size,
                           FILE *img);

int main(int argc, char **argv)
{
    char *progname = argv[0];

    /* process command line options */
    options.vm = 0;
    options.extended = 0;
    while ((argc > 1) && (argv[1][0] == '-') && (argv[1][1] == '-')) {
        char *option = &argv[1][2];

        if (strcmp(option, "vm") == 0) {
            options.vm = 1;
        } else if (strcmp(option, "extended") == 0) {
            options.extended = 1;
        } else {
            error("%s: invalid option\nusage: %s %s\n", progname,
                  progname, ARGS);
        }
        argc--;
        argv++;
    }
    if (options.vm == 1) {
        error("%s: option --vm not implemented\n", progname);
    }
    if (argc < 3) {
        /* at least 3 args (createimage bootblock main) */
        error("usage: %s %s\n", progname, ARGS);
    }
    create_image(argc - 1, argv + 1);
    return 0;
}

/* TODO: [p1-task4] assign your task_info_t somewhere in 'create_image' */
static void create_image(int nfiles, char *files[])
{
    int tasknum = nfiles - 2;
    int nbytes_kernel = 0;
    int phyaddr = 0;
    uint32_t appinfo_offset = 0;
    uint32_t appinfo_size = 0;
    uint32_t batch_offset = 0;
    const uint32_t batch_size = BATCH_FILE_SECTOR_COUNT * SECTOR_SIZE;
    FILE *fp = NULL, *img = NULL;
    Elf64_Ehdr ehdr;
    Elf64_Phdr phdr;

    assert(tasknum <= TASK_MAXNUM);
    memset(taskinfo, 0, sizeof(taskinfo));

    /* open the image file */
    img = fopen(IMAGE_FILE, "w");
    assert(img != NULL);

    /* for each input file */
    for (int fidx = 0; fidx < nfiles; ++fidx) {

        int taskidx = fidx - 2;
        const char *filename = files[fidx];
        uint64_t max_vaddr = 0;
        uint64_t entrypoint = 0;
        int start_phyaddr = phyaddr;

        /* open input file */
        fp = fopen(filename, "r");
        assert(fp != NULL);

        /* read ELF header */
        read_ehdr(&ehdr, fp);
        printf("0x%04lx: %s\n", ehdr.e_entry, filename);
        entrypoint = get_entrypoint(ehdr);
        if (taskidx >= 0) {
            max_vaddr = entrypoint;
        }

        /* for each program header */
        for (int ph = 0; ph < ehdr.e_phnum; ph++) {

            /* read program header */
            read_phdr(&phdr, fp, ph, ehdr);

            if (phdr.p_type != PT_LOAD) continue;

            /* write segment to the image */
            write_segment(phdr, fp, img, &phyaddr);

            /* update nbytes_kernel */
            if (fidx == 1) {
                nbytes_kernel += get_filesz(phdr);
            }
            if (taskidx >= 0) {
                uint64_t seg_end = phdr.p_vaddr + get_memsz(phdr);
                if (seg_end > max_vaddr) {
                    max_vaddr = seg_end;
                }
            }
        }

        /* write padding bytes */
        /**
         * TODO:
         * 1. [p1-task3] do padding so that the kernel and every app program
         *  occupies the same number of sectors
         * 2. [p1-task4] only padding bootblock is allowed!
         */
        if (strcmp(filename, "bootblock") == 0) {
            write_padding(img, &phyaddr, SECTOR_SIZE);
        }

        if (taskidx >= 0) {
            task_info_t *info = &taskinfo[taskidx];
            strncpy(info->name, filename, TASK_NAME_LEN - 1);
            info->offset = start_phyaddr;
            info->filesz = phyaddr - start_phyaddr;
            info->entry = entrypoint;
            if (max_vaddr > entrypoint) {
                info->memsz = (uint32_t)(max_vaddr - entrypoint);
            } else {
                info->memsz = info->filesz;
            }
        }

        fclose(fp);
    }

    appinfo_offset = phyaddr;
    appinfo_size = sizeof(task_info_t) * tasknum;

    if (tasknum > 0) {
        size_t written = fwrite(taskinfo, sizeof(task_info_t), tasknum, img);
        assert(written == (size_t)tasknum);
        phyaddr += appinfo_size;
    }

    int aligned_end = ((phyaddr + SECTOR_SIZE - 1) / SECTOR_SIZE) * SECTOR_SIZE;
    write_padding(img, &phyaddr, aligned_end);

    batch_offset = phyaddr;
    write_padding(img, &phyaddr, phyaddr + batch_size);

    write_img_info(nbytes_kernel, tasknum, appinfo_offset, appinfo_size,
                   batch_offset, batch_size, img);

    fclose(img);
}

static void read_ehdr(Elf64_Ehdr * ehdr, FILE * fp)
{
    int ret;

    ret = fread(ehdr, sizeof(*ehdr), 1, fp);
    assert(ret == 1);
    assert(ehdr->e_ident[EI_MAG1] == 'E');
    assert(ehdr->e_ident[EI_MAG2] == 'L');
    assert(ehdr->e_ident[EI_MAG3] == 'F');
}

static void read_phdr(Elf64_Phdr * phdr, FILE * fp, int ph,
                      Elf64_Ehdr ehdr)
{
    int ret;

    fseek(fp, ehdr.e_phoff + ph * ehdr.e_phentsize, SEEK_SET);
    ret = fread(phdr, sizeof(*phdr), 1, fp);
    assert(ret == 1);
    if (options.extended == 1) {
        printf("\tsegment %d\n", ph);
        printf("\t\toffset 0x%04lx", phdr->p_offset);
        printf("\t\tvaddr 0x%04lx\n", phdr->p_vaddr);
        printf("\t\tfilesz 0x%04lx", phdr->p_filesz);
        printf("\t\tmemsz 0x%04lx\n", phdr->p_memsz);
    }
}

static uint64_t get_entrypoint(Elf64_Ehdr ehdr)
{
    return ehdr.e_entry;
}

static uint32_t get_filesz(Elf64_Phdr phdr)
{
    return phdr.p_filesz;
}

static uint32_t get_memsz(Elf64_Phdr phdr)
{
    return phdr.p_memsz;
}

static void write_segment(Elf64_Phdr phdr, FILE *fp, FILE *img, int *phyaddr)
{
    if (phdr.p_memsz != 0 && phdr.p_type == PT_LOAD) {
        /* write the segment itself */
        /* NOTE: expansion of .bss should be done by kernel or runtime env! */
        if (options.extended == 1) {
            printf("\t\twriting 0x%04lx bytes\n", phdr.p_filesz);
        }
        fseek(fp, phdr.p_offset, SEEK_SET);
        while (phdr.p_filesz-- > 0) {
            fputc(fgetc(fp), img);
            (*phyaddr)++;
        }
    }
}

static void write_padding(FILE *img, int *phyaddr, int new_phyaddr)
{
    if (options.extended == 1 && *phyaddr < new_phyaddr) {
        printf("\t\twrite 0x%04x bytes for padding\n", new_phyaddr - *phyaddr);
    }

    while (*phyaddr < new_phyaddr) {
        fputc(0, img);
        (*phyaddr)++;
    }
}

static void write_img_info(int nbytes_kernel, short tasknum,
                           uint32_t appinfo_offset, uint32_t appinfo_size,
                           uint32_t batch_offset, uint32_t batch_size,
                           FILE *img)
{
    uint16_t kernel_sectors = NBYTES2SEC(nbytes_kernel);
    uint16_t tasks = tasknum >= 0 ? (uint16_t)tasknum : 0;
    const uint16_t signature = 0xaa55;

    fseek(img, BOOT_INFO_BATCH_OFFSET_OFFSET, SEEK_SET);
    fwrite(&batch_offset, sizeof(uint32_t), 1, img);

    fseek(img, BOOT_INFO_BATCH_SIZE_OFFSET, SEEK_SET);
    fwrite(&batch_size, sizeof(uint32_t), 1, img);

    fseek(img, APP_INFO_OFFSET_LOC, SEEK_SET);
    fwrite(&appinfo_offset, sizeof(uint32_t), 1, img);
    fwrite(&appinfo_size, sizeof(uint32_t), 1, img);

    fseek(img, OS_SIZE_LOC, SEEK_SET);
    fwrite(&kernel_sectors, sizeof(uint16_t), 1, img);

    fseek(img, TASK_NUM_LOC, SEEK_SET);
    fwrite(&tasks, sizeof(uint16_t), 1, img);

    fseek(img, SECTOR_SIZE - 2, SEEK_SET);
    fwrite(&signature, sizeof(uint16_t), 1, img);
}

/* print an error message and exit */
static void error(char *fmt, ...)
{
    va_list args;

    va_start(args, fmt);
    vfprintf(stderr, fmt, args);
    va_end(args);
    if (errno != 0) {
        perror(NULL);
    }
    exit(EXIT_FAILURE);
}
