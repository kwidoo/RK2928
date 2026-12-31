/*
 * One-shot start of another kernel from the running R104 kernel 3.0.36+.
 *
 * insmod only prepares: it copies the image to free RAM and replaces the
 * restart hook. Nothing else happens until "reboot". Then Linux unmounts the
 * file systems and shuts devices down as usual, and calls r104_go() instead of
 * the reset. rmmod puts the old hook back.
 *
 * No kernel headers: the layout of struct module (0x150 bytes, init at 0xbc,
 * exit at 0x148) is taken from the board's own modules (ump.ko, vpu_service.ko).
 */
typedef unsigned int u32;
extern int printk(const char *, ...);
extern unsigned long __get_free_pages(unsigned int, unsigned int);
extern void free_pages(unsigned long, unsigned int);
extern unsigned long kallsyms_lookup_name(const char *);
extern void (*arm_pm_restart)(char, const char *);

extern const u32 image[], image_end[];
extern const u32 tramp[], tramp_end[];

#define DST    0x60408000u
#define ORDER  10			/* 4 MiB, the largest piece 3.0 can give */
#define ORDER2 7			/* 512 KiB for the rest */
#define PART   (4096u << ORDER)
#define PA(v)  ((u32)(v) - 0xc0000000u + 0x60000000u)
#define GFP_KERNEL 0xd0

static void (*old_restart)(char, const char *);
static void (*f_identity)(char), (*f_l1)(void), (*f_l2off)(void);
static u32 buf, buf2, tpage, len, sum;

static u32 checksum(const u32 *p, u32 n) { u32 s = 0; while (n--) s = ((s << 1) | (s >> 31)) + *p++; return s; }

static void r104_go(char mode, const char *cmd)
{
	asm volatile("cpsid if");
	f_identity(mode);		/* 1:1 map of physical addresses */
	f_l1();				/* image, trampoline and page tables: L1 -> L2 */
	f_l2off();			/* L2 -> RAM, then L2 off; L1 stays on for the stack */
	asm volatile("mcr p15, 0, %0, c7, c5, 0\n dsb\n isb" :: "r"(0));
	/* the rest needs no stack: the trampoline turns L1 off and cleans it */
	((void (*)(u32, u32, u32, u32))PA(tpage))(PA(buf2), PA(buf), len, sum);
}

static unsigned long need(const char *n)
{
	unsigned long a = kallsyms_lookup_name(n);
	printk("r104_write: %s = %08lx\n", n, a);
	return a;
}

int init_module(void)
{
	u32 i, n = (image_end - image), tn = (tramp_end - tramp);

	f_identity = (void *)need("setup_mm_for_reboot");
	f_l1 = (void *)need("v7_flush_kern_cache_all");
	f_l2off = (void *)need("l2x0_disable");
	if (!f_identity || !f_l1 || !f_l2off) return -22;
	len = n * 4;
	if (len <= PART || len > PART + (4096u << ORDER2) || tn > 1024) return -27;
	buf = __get_free_pages(GFP_KERNEL, ORDER);
	buf2 = __get_free_pages(GFP_KERNEL, ORDER2);
	tpage = __get_free_pages(GFP_KERNEL, 0);
	if (!buf || !buf2 || !tpage) goto fail;
	/* neither copy may lie where the new image goes */
	if ((PA(buf2) < DST + len && PA(buf2) + len - PART > DST) || (PA(buf) < DST + len && PA(buf) + PART > DST) || (PA(tpage) < DST + len && PA(tpage) + 4096 > DST)) goto fail;
	for (i = 0; i < n; i++) ((volatile u32 *)(i < PART / 4 ? buf : buf2))[i % (PART / 4)] = image[i];
	for (i = 0; i < tn; i++) ((volatile u32 *)tpage)[i] = tramp[i];
	sum = checksum(image, n);
	for (i = 0; i < n; i++) if (((volatile u32 *)(i < PART / 4 ? buf : buf2))[i % (PART / 4)] != image[i]) goto fail;
	old_restart = arm_pm_restart;
	arm_pm_restart = r104_go;
	printk("r104_write: ready, %u bytes at %08x, sum %08x. The next reboot starts the NAND writer once.\n", len, PA(buf), sum);
	return 0;
fail:
	if (buf) free_pages(buf, ORDER);
	if (buf2) free_pages(buf2, ORDER2);
	if (tpage) free_pages(tpage, 0);
	printk("r104_write: not armed\n");
	return -12;
}

void cleanup_module(void)
{
	arm_pm_restart = old_restart;
	free_pages(buf, ORDER);
	free_pages(buf2, ORDER2);
	free_pages(tpage, 0);
	printk("r104_write: disarmed, reboot works as before\n");
}
