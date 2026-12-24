/* SPDX-License-Identifier: MIT */
/*
 * Demand paging of a RAM-boot image's paged section (D89, doc/paging.md).
 *
 * ld.script links the big optional libraries at PMB887X_PAGED_VBASE, which is no RAM, and loads
 * them after .data. Every page of that range starts unmapped. Resident (from boot): a fault maps
 * the page onto its loaded bytes. Card (after paging_card_attach() found the payload on the
 * card): a page lives in one frame of a pool or nowhere; a fault on a page without a frame waits
 * while the pager thread reads it from the card's raw sectors and checks its CRC-32. CLOCK picks
 * the frame to reuse: a frame's page is unmapped once (a later access maps it again without I/O)
 * before it is given up. Nothing paged is ever written.
 *
 * pmb887x_pgfault.S calls pmb887x_pgabort() with IRQs masked for every fault in the paged range.
 * Faults from interrupt context, or with IRQs off or the scheduler locked when a page has to be
 * read, stop the phone; the pager's own code, the card driver and everything they use are not
 * paged (ld.script).
 */
#include <nuttx/config.h>

#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <syslog.h>
#include <unistd.h>

#include <nuttx/arch.h>
#include <nuttx/crc32.h>
#include <nuttx/fs/fat.h>
#include <nuttx/fs/ioctl.h>
#include <nuttx/irq.h>
#include <nuttx/kmalloc.h>
#include <nuttx/kthread.h>
#include <nuttx/mm/mm.h>
#include <nuttx/sched.h>
#include <nuttx/semaphore.h>

#include <hal/os.h>
#include <platform/paging.h>
#include <platform/sd.h>

#include "arm.h"
#include "arm_internal.h"
#include "chip.h"
#include "sched/sched.h"

#if defined(CONFIG_FW89_RAMBOOT) && !defined(CONFIG_PMB887X_SGOLD_DIAG)

#define PAGE           4096u
#define SECTOR         512u
#define NPAGES_MAX     (PMB887X_PAGED_VSIZE / PAGE)
#define NO_FRAME       0xFFFFu
#define FILLING        0xFFFEu /* frame_of[]: the pager is reading the page */
#define NO_PAGE        0xFFFFu /* frame_page[] */
#define PTE_RO         (PTE_TYPE_SMALL | PTE_CACHEABLE | PTE_BUFFERABLE | PTE_SMALL_AP_UNO_SRO)
#define PREFETCH       0xFFFFFFFFu /* pmb887x_pgfault.S's FSR for a prefetch abort */
#define MAX_RUNS       64
#define HEADER_BYTES   256u
#define HEADER_SIZE    0x5Cu /* the payload's size in its header (tools/ramboot/mkram.py) */
#define PROBES         3
#define ATTEMPTS       3
#define PAGER_PRIORITY 210
#define PAGER_STACK    3072
#define WORKING_SET_MS 1000

extern uint8_t _slocked[], _elocked[];
extern uint8_t _spaged[], _epaged[], _lpaged[], _fw89_header[];

struct waiter {
	struct waiter *next;
	uint32_t page;
	sem_t sem;
};

struct run {
	uint32_t sector;    /* on the card */
	uint32_t nsectors;
	uint32_t first;     /* the run's first sector in the file */
};

static uint32_t g_l2[NPAGES_MAX] __attribute__((aligned(1024)));
static uint16_t g_frame_of[NPAGES_MAX];
static uint32_t g_stamp[NPAGES_MAX];

static struct {
	uint32_t npages;
	uint8_t state;
	bool told;          /* "stays resident" said once */
	uint32_t seq;
	uint32_t *crc;      /* [npages] */
	uint8_t *pool;
	uint16_t *frame_page;
	uint8_t *ref;
	uint32_t nframes;
	uint32_t hand;
	struct run runs[MAX_RUNS];
	uint32_t nruns;
	uint32_t file_sector; /* the paged bytes' first sector in the file */
	int fd;
	struct waiter *waiters;
	sem_t work;
	pid_t pager;
	struct paging_stats st;
} g_pg = {.fd = -1, .pager = -1};

static inline uintptr_t page_va(uint32_t page) {
	return PMB887X_PAGED_VBASE + page * PAGE;
}

static inline uint8_t *page_load(uint32_t page) {
	return _lpaged + page * PAGE;
}

static inline uint8_t *frame_mem(uint32_t frame) {
	return g_pg.pool + frame * PAGE;
}

/* The table walk reads memory, not the D-cache. */
static void set_pte(uint32_t page, uint32_t value) {
	uint32_t *pte = &g_l2[page];

	*pte = value;
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 1\n\t" /* clean the line */
	                 "mcr p15, 0, %1, c7, c10, 4\n\t" /* drain the write buffer */
	                 "mcr p15, 0, %2, c8, c7, 1"      /* the TLB entry */
	        :
	        : "r"(pte), "r"(0), "r"(page_va(page))
	        : "memory");
}

static void tables_flush(void) {
	pmb887x_dcache_clean((uintptr_t)g_l2, (uintptr_t)(g_l2 + NPAGES_MAX));
	__asm__ volatile("mcr p15, 0, %0, c8, c7, 0" : : "r"(0) : "memory");
}

void pmb887x_paging_map_l1(uint32_t *l1) {
	for (uint32_t mib = 0; mib < PMB887X_PAGED_VSIZE >> 20; mib++)
		l1[(PMB887X_PAGED_VBASE >> 20) + mib] =
		        (uint32_t)&g_l2[mib * 256] | PMD_TYPE_COARSE | PMD_BIT4 | PMD_DOMAIN(0);
}

void pmb887x_paging_init(void) {
	static_assert(PMB887X_PAGED_VBASE % (1u << 20) == 0, "the paged range has its own L1 entries");

	g_pg.npages = (uint32_t)(_epaged - _spaged) / PAGE;
	memset(g_l2, 0, sizeof(g_l2));
	for (uint32_t p = 0; p < NPAGES_MAX; p++)
		g_frame_of[p] = NO_FRAME;
	tables_flush();
	g_pg.state = PAGING_RESIDENT;
	g_pg.st.state = PAGING_RESIDENT;
	g_pg.st.pages = g_pg.npages;
}

/* CONFIG_MM_REGIONS 2: the second region is the payload's paged bytes, added at the switch. */
void arm_addregion(void) {
}

bool pmb887x_paging_overlaps(uintptr_t addr, size_t len) {
	return addr < PMB887X_PAGED_VBASE + PMB887X_PAGED_VSIZE &&
	       addr + len > PMB887X_PAGED_VBASE;
}

static void put_hex(uint32_t v) {
	char buf[9];

	for (int i = 7; i >= 0; i--, v >>= 4)
		buf[i] = "0123456789abcdef"[v & 0xF];
	buf[8] = '\0';
	pmb887x_lowputs(buf);
}

/* Straight to the UART, as the console's own path may be what is waiting. */
static _Noreturn void stop(uint32_t *regs, uint32_t addr, const char *why) {
	struct tcb_s *tcb = this_task();

	up_irq_save();
	pmb887x_lowputs("\nPANIC paging: fault at ");
	put_hex(addr);
	if (regs) {
		pmb887x_lowputs(" from PC ");
		put_hex(regs[REG_PC]);
	}
	pmb887x_lowputs(" ");
	pmb887x_lowputs(why);
#if CONFIG_TASK_NAME_SIZE > 0
	pmb887x_lowputs(" (");
	pmb887x_lowputs(tcb->name);
	pmb887x_lowputs(")");
#endif
	pmb887x_lowputs("\n");
	if (regs)
		PANIC_WITH_REGS("paging", regs);
	PANIC();
}

/* pmb887x_program.c, and where a fault it claimed resumes (pc, sp, cpsr, r0) */
uint32_t pmb887x_program_fault(uint32_t spsr, uint32_t pc, uint32_t why);
extern uint32_t g_program_resume[4];

/* A program's bad pointer into the paged range ends the program, not the phone, as one anywhere
 * else does (D111): the frame then resumes in the program's exit path. */
static bool program_ends(uint32_t *regs, uint32_t fsr) {
	uint32_t why = fsr == PREFETCH ? 2 : 1; /* as in pmb887x_progfault.S */

	if (!pmb887x_program_fault(regs[REG_CPSR], regs[REG_PC], why))
		return false;
	regs[REG_PC] = g_program_resume[0];
	regs[REG_SP] = g_program_resume[1];
	regs[REG_CPSR] = g_program_resume[2];
	regs[REG_R0] = g_program_resume[3];
	return true;
}

uint32_t pmb887x_pgabort(uint32_t *regs, uint32_t addr, uint32_t fsr) {
	uint32_t page = (addr - PMB887X_PAGED_VBASE) / PAGE;
	uint32_t cpsr = regs[REG_CPSR];
	uint32_t mode = cpsr & PSR_MODE_MASK;
	struct tcb_s *tcb = this_task();

	/* a store to read-only paged memory */
	bool denied = fsr != PREFETCH && (fsr & FSR_MASK) != FSR_PAGE && (fsr & FSR_MASK) != FSR_SECT;
	bool outside = page >= g_pg.npages || g_pg.state == PAGING_NONE;
	if ((denied || outside) && program_ends(regs, fsr))
		return 0;
	if (denied)
		arm_dataabort(regs);
	if (outside)
		stop(regs, addr, "outside the paged section");
	if (up_interrupt_context() || (mode != PSR_MODE_SYS && mode != PSR_MODE_USR))
		stop(regs, addr, "in interrupt context");
	if (tcb->pid == g_pg.pager)
		stop(regs, addr, "in the pager");

	bool cannot_wait = (cpsr & PSR_I_BIT) != 0 || tcb->lockcount > 0 || is_idle_task(tcb);
	if (cannot_wait) {
		g_pg.st.irq_off++;
		g_pg.st.last_irq_off_pc = regs[REG_PC];
	}
	if (regs[REG_PC] >= (uintptr_t)_slocked && regs[REG_PC] < (uintptr_t)_elocked) {
		g_pg.st.locked_code++;
		g_pg.st.last_locked_pc = regs[REG_PC];
	}

	if (g_pg.state == PAGING_RESIDENT) {
		set_pte(page, (uint32_t)page_load(page) | PTE_RO);
		g_stamp[page] = ++g_pg.seq;
		g_pg.st.soft++;
		return 0;
	}
	uint16_t frame = g_frame_of[page];
	if (frame < FILLING) {
		set_pte(page, (uint32_t)frame_mem(frame) | PTE_RO);
		g_pg.ref[frame] = 1;
		g_pg.st.soft++;
		return 0;
	}
	if (cannot_wait)
		stop(regs, addr, "needs the card with interrupts off or the scheduler locked");
	return page + 1;
}

void pmb887x_pgwait(uint32_t page) {
	struct waiter w = {.page = page};
	struct waiter **tail;

	nxsem_init(&w.sem, 0, 0);
	sched_lock();
	if (g_frame_of[page] < FILLING) {
		sched_unlock();
		nxsem_destroy(&w.sem);
		return;
	}
	for (tail = &g_pg.waiters; *tail; tail = &(*tail)->next)
		;
	*tail = &w;
	sched_unlock();
	nxsem_post(&g_pg.work);
	nxsem_wait_uninterruptible(&w.sem);
	nxsem_destroy(&w.sem);
}

/* sched_lock held. A free frame, or one CLOCK gives up; its page unmapped. */
static uint32_t take_frame(void) {
	for (;;) {
		uint32_t f = g_pg.hand;
		uint16_t p = g_pg.frame_page[f];

		g_pg.hand = (f + 1) % g_pg.nframes;
		if (p == NO_PAGE)
			return f;
		if (g_pg.ref[f]) {
			g_pg.ref[f] = 0;
			set_pte(p, 0);
			continue;
		}
		set_pte(p, 0);
		g_frame_of[p] = NO_FRAME;
		g_pg.frame_page[f] = NO_PAGE;
		g_pg.st.evictions++;
		return f;
	}
}

/* The page's 8 sectors from the file's runs on the card, without FAT and without log lines. */
static int read_page(uint32_t page, uint8_t *buf) {
	uint32_t sector = g_pg.file_sector + page * (PAGE / SECTOR);
	uint32_t left = PAGE / SECTOR;

	for (uint32_t i = 0; left && i < g_pg.nruns; i++) {
		const struct run *r = &g_pg.runs[i];

		if (sector < r->first || sector >= r->first + r->nsectors)
			continue;
		uint32_t n = r->first + r->nsectors - sector;
		if (n > left)
			n = left;
		int ret = sd_read_quiet(r->sector + (sector - r->first), buf, n);
		if (ret < 0)
			return ret;
		buf += n * SECTOR;
		sector += n;
		left -= n;
	}
	return left ? -ERANGE : 0;
}

static int load_page(uint32_t page, uint8_t *buf) {
	int ret = -EIO;

	if (g_pg.st.card_gone)
		return -ENODEV;
	for (int attempt = 0; attempt < ATTEMPTS; attempt++) {
		if (attempt)
			g_pg.st.retries++;
		ret = read_page(page, buf);
		if (ret == 0 && crc32(buf, PAGE) == g_pg.crc[page])
			return 0;
		if (ret == 0)
			ret = -EILSEQ;
		if (ret == -ENODEV)
			break;
	}
	return ret;
}

static _Noreturn void fill_failed(uint32_t page, int err) {
	char why[96];

	snprintf(why, sizeof(why), "can't be loaded: page +%08lx of fw89.img %s (%d)",
	         (unsigned long)(_lpaged - _fw89_header + page * PAGE),
	         g_pg.st.card_gone || err == -ENODEV ? "has no card"
	         : err == -EILSEQ ? "differs from the payload (CRC)"
	                          : "doesn't read",
	         err);
	stop(NULL, page_va(page), why);
}

/* One request: false when no waiter needs a page read. */
static bool fill_one(void) {
	uint32_t page = NO_PAGE;

	sched_lock();
	for (struct waiter *w = g_pg.waiters; w; w = w->next) {
		if (g_frame_of[w->page] == NO_FRAME) {
			page = w->page;
			break;
		}
	}
	if (page == NO_PAGE) {
		sched_unlock();
		return false;
	}
	uint32_t frame = take_frame();
	g_pg.frame_page[frame] = page;
	g_frame_of[page] = FILLING;
	sched_unlock();

	uint64_t start = hal_time_us();
	int ret = load_page(page, frame_mem(frame));
	if (ret < 0)
		fill_failed(page, ret);
	uint32_t us = (uint32_t)(hal_time_us() - start);

	sched_lock();
	g_frame_of[page] = frame;
	g_pg.ref[frame] = 1;
	set_pte(page, (uint32_t)frame_mem(frame) | PTE_RO);
	for (struct waiter **w = &g_pg.waiters; *w;) {
		if ((*w)->page == page) {
			struct waiter *done = *w;
			*w = done->next;
			nxsem_post(&done->sem);
		} else {
			w = &(*w)->next;
		}
	}
	g_pg.st.hard++;
	g_pg.st.fill_us += us;
	if (us > g_pg.st.fill_max_us)
		g_pg.st.fill_max_us = us;
	sched_unlock();
	return true;
}

static int pager_main(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	for (;;) {
		nxsem_wait_uninterruptible(&g_pg.work);
		while (fill_one())
			;
	}
	return 0;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...) {
	va_list ap;

	va_start(ap, fmt);
	hal_vlog(HAL_LOG_INFO, fmt, ap);
	va_end(ap);
}

static void stay_resident(const char *why) {
	if (!g_pg.told)
		say("paging: %s: all %lu KiB of paged code stay resident", why,
		    (unsigned long)(g_pg.npages * PAGE / 1024));
	g_pg.told = true;
}

static uint32_t payload_size(void) {
	return *(const uint32_t *)(_fw89_header + HEADER_SIZE);
}

/* The file's header and size must be the payload's. 0, or why not. */
static const char *same_payload(int fd) {
	struct stat st;
	uint8_t head[HEADER_BYTES];

	if (fstat(fd, &st) < 0)
		return "can't stat it";
	if ((uint32_t)st.st_size != payload_size())
		return "has another size than the payload";
	if (pread(fd, head, sizeof(head), 0) != (ssize_t)sizeof(head))
		return "can't be read";
	if (memcmp(head, _fw89_header, sizeof(head)) != 0)
		return "is another build";
	return NULL;
}

/* The runs of fd through FAT (NuttX patch 0009, which also pins the file). */
static int get_runs(int fd, struct run *runs, uint32_t *nruns) {
	struct fat_extent_s ext[MAX_RUNS];
	struct fat_extents_s req = {.max = MAX_RUNS, .extent = ext};

	if (ioctl(fd, FIOC_FATEXTENTS, (unsigned long)(uintptr_t)&req) < 0)
		return -errno;
	if (req.sectorsize != SECTOR)
		return -EINVAL;
	uint32_t first = 0;
	for (uint32_t i = 0; i < req.count; i++) {
		runs[i].sector = ext[i].sector;
		runs[i].nsectors = ext[i].nsectors;
		runs[i].first = first;
		first += ext[i].nsectors;
	}
	*nruns = req.count;
	return 0;
}

static void recheck(const char *path) {
	struct run runs[MAX_RUNS];
	uint32_t nruns = 0;
	int fd = open(path, O_RDONLY);
	const char *why = fd < 0 ? "is gone" : same_payload(fd);

	if (!why && (get_runs(fd, runs, &nruns) < 0 || nruns != g_pg.nruns ||
	                    memcmp(runs, g_pg.runs, nruns * sizeof(runs[0])) != 0))
		why = "lies elsewhere on the card";
	if (why) {
		if (fd >= 0)
			close(fd);
		say("paging: the card is back but %s %s: a page fault now stops FW89", path, why);
		return;
	}
	if (g_pg.fd >= 0)
		close(g_pg.fd);
	g_pg.fd = fd;
	g_pg.st.card_gone = false;
	say("paging: the card is back with %s", path);
}

static int newer_first(const void *a, const void *b) {
	uint32_t sa = g_stamp[*(const uint32_t *)a], sb = g_stamp[*(const uint32_t *)b];

	return sa < sb ? 1 : sa > sb ? -1 : 0;
}

/* pages[] (npages long): the pages ever touched, most recently touched first; returns how many. */
static uint32_t working_set(uint32_t *pages) {
	uint32_t count = 0;

	for (uint32_t p = 0; p < g_pg.npages; p++)
		if (g_stamp[p])
			pages[count++] = p;
	qsort(pages, count, sizeof(pages[0]), newer_first);
	return count;
}

static int switch_to_card(const char *path, int fd) {
	uint32_t npages = g_pg.npages;
	uint32_t nframes = CONFIG_FW89_PAGING_POOL_KB * 1024u / PAGE;
	int ret;

	if (nframes > npages)
		nframes = npages;
	ret = get_runs(fd, g_pg.runs, &g_pg.nruns);
	if (ret < 0) {
		stay_resident(ret == -E2BIG ? "fw89.img is in too many pieces on the card"
		                            : "the card's file system doesn't give fw89.img's sectors");
		return ret;
	}
	g_pg.file_sector = (uint32_t)(_lpaged - _fw89_header) / SECTOR;

	g_pg.crc = kmm_malloc(npages * sizeof(uint32_t));
	uint8_t *probe = kmm_memalign(HAL_DCACHE_LINE, PAGE);
	uint32_t *keep = kmm_malloc(npages * sizeof(uint32_t));
	if (!g_pg.crc || !probe || !keep) {
		ret = -ENOMEM;
		stay_resident("no RAM for the page table");
		goto fail;
	}
	for (uint32_t p = 0; p < npages; p++)
		g_pg.crc[p] = crc32(page_load(p), PAGE);
	const uint32_t probes[PROBES] = {0, npages / 2, npages - 1};
	for (int i = 0; i < PROBES; i++) {
		ret = load_page(probes[i], probe);
		if (ret < 0) {
			char why[80];
			snprintf(why, sizeof(why), "page %lu of %s doesn't match the payload (%d)",
			         (unsigned long)probes[i], path, ret);
			stay_resident(why);
			goto fail;
		}
	}

	/* The pages used in the last second go into the pool, so the switch reads nothing. */
	sched_lock();
	for (uint32_t p = 0; p < npages; p++)
		g_l2[p] = 0;
	tables_flush();
	sched_unlock();
	hal_msleep(WORKING_SET_MS);

	for (;;) {
		g_pg.pool = kmm_memalign(PAGE, nframes * PAGE);
		if (g_pg.pool || nframes <= 64)
			break;
		nframes /= 2;
	}
	g_pg.frame_page = kmm_malloc(nframes * sizeof(uint16_t));
	g_pg.ref = kmm_zalloc(nframes);
	if (!g_pg.pool || !g_pg.frame_page || !g_pg.ref) {
		ret = -ENOMEM;
		stay_resident("no RAM for the frames");
		goto fail;
	}
	g_pg.nframes = nframes;
	uint32_t held = working_set(keep);
	if (held > nframes)
		held = nframes;
	for (uint32_t f = 0; f < nframes; f++) {
		g_pg.frame_page[f] = NO_PAGE;
		if (f < held)
			memcpy(frame_mem(f), page_load(keep[f]), PAGE);
	}
	pmb887x_dcache_clean((uintptr_t)g_pg.pool, (uintptr_t)(g_pg.pool + nframes * PAGE));

	nxsem_init(&g_pg.work, 0, 0);
	g_pg.pager = kthread_create("pager", PAGER_PRIORITY, PAGER_STACK, pager_main, NULL);
	if (g_pg.pager < 0) {
		ret = g_pg.pager;
		stay_resident("no pager thread");
		goto fail;
	}

	sched_lock();
	for (uint32_t p = 0; p < npages; p++) {
		g_l2[p] = 0;
		g_frame_of[p] = NO_FRAME;
	}
	for (uint32_t f = 0; f < held; f++) {
		g_frame_of[keep[f]] = (uint16_t)f;
		g_pg.frame_page[f] = (uint16_t)keep[f];
		g_pg.ref[f] = 1;
		g_l2[keep[f]] = (uint32_t)frame_mem(f) | PTE_RO;
	}
	tables_flush();
	g_pg.state = PAGING_CARD;
	sched_unlock();

	/* Nothing maps the loaded bytes any more. */
	umm_addregion(_lpaged, npages * PAGE);
	g_pg.fd = fd;
	g_pg.st.state = PAGING_CARD;
	g_pg.st.frames = nframes;
	g_pg.st.runs = g_pg.nruns;
	g_pg.st.heap_bytes = npages * PAGE;
	kmm_free(keep);
	kmm_free(probe);
	say("paging: on: %s in %lu runs, %lu KiB paged, %lu KiB of frames (%lu in use), %lu KiB to "
	    "the heap",
	    path, (unsigned long)g_pg.nruns, (unsigned long)(npages * PAGE / 1024),
	    (unsigned long)(nframes * PAGE / 1024), (unsigned long)held,
	    (unsigned long)(npages * PAGE / 1024));
	return 0;

fail:
	kmm_free(keep);
	kmm_free(probe);
	kmm_free(g_pg.crc);
	kmm_free(g_pg.pool);
	kmm_free(g_pg.frame_page);
	kmm_free(g_pg.ref);
	g_pg.crc = NULL;
	g_pg.pool = NULL;
	g_pg.frame_page = NULL;
	g_pg.ref = NULL;
	return ret;
}

int paging_card_attach(const char *path) {
	if (g_pg.state == PAGING_CARD) {
		if (path && g_pg.st.card_gone)
			recheck(path);
		return 0;
	}
	if (g_pg.state != PAGING_RESIDENT || g_pg.npages == 0)
		return 0;
	if (!path) {
		stay_resident("no card");
		return -ENODEV;
	}
	int fd = open(path, O_RDONLY);
	if (fd < 0) {
		int err = -errno;
		char why[64];
		snprintf(why, sizeof(why), "no %s", path);
		stay_resident(why);
		return err;
	}
	const char *other = same_payload(fd);
	if (other) {
		char why[96];
		snprintf(why, sizeof(why), "%s %s", path, other);
		stay_resident(why);
		close(fd);
		return -ENOENT;
	}
	int ret = switch_to_card(path, fd);
	if (ret < 0)
		close(fd);
	return ret;
}

void paging_card_detach(void) {
	if (g_pg.state != PAGING_CARD || g_pg.st.card_gone)
		return;
	g_pg.st.card_gone = true;
	say("paging: the card holding fw89.img was removed: a page fault while it is out stops FW89");
}

void paging_get_stats(struct paging_stats *stats) {
	sched_lock();
	*stats = g_pg.st;
	stats->mapped = 0;
	stats->held = 0;
	for (uint32_t p = 0; p < g_pg.npages; p++) {
		stats->mapped += g_l2[p] != 0;
		stats->held += g_frame_of[p] < FILLING;
	}
	sched_unlock();
}

void paging_drop(void) {
	sched_lock();
	for (uint32_t p = 0; p < g_pg.npages; p++)
		g_l2[p] = 0;
	if (g_pg.state == PAGING_CARD) {
		for (uint32_t f = 0; f < g_pg.nframes; f++) {
			uint16_t p = g_pg.frame_page[f];
			if (p == NO_PAGE || g_frame_of[p] == FILLING)
				continue;
			g_frame_of[p] = NO_FRAME;
			g_pg.frame_page[f] = NO_PAGE;
		}
	}
	tables_flush();
	sched_unlock();
}

#else /* !CONFIG_FW89_RAMBOOT */

int paging_card_attach(const char *path) {
	(void)path;
	return 0;
}

void paging_card_detach(void) {
}

void paging_get_stats(struct paging_stats *stats) {
	memset(stats, 0, sizeof(*stats));
}

void paging_drop(void) {
}

#endif
