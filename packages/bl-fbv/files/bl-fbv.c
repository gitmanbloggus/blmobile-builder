/* bl-fbv: minimal framebuffer image viewer (PNG/JPEG) for Balloon Linux Mobile.
 * Fit-to-screen (nearest neighbor), 16/32bpp via fb bitfields, wait-key.
 * Static, -Os. Usage: bl-fbv <image.png|image.jpg>
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <linux/fb.h>
#include <png.h>
#include <jpeglib.h>
#include <setjmp.h>

static int fb_fd = -1;
static struct fb_var_screeninfo vi;
static struct fb_fix_screeninfo fi;
static unsigned char *fbmem;
static size_t fbsize;

struct img { int w, h; unsigned char *rgb; };

static void die(const char *m) { fprintf(stderr, "bl-fbv: %s\n", m); exit(1); }

static int has_ext(const char *p, const char *e)
{
	size_t n = strlen(p), m = strlen(e);
	return n > m && strcasecmp(p + n - m, e) == 0;
}

static struct img read_png(const char *path)
{
	struct img im = {0, 0, 0};
	FILE *f = fopen(path, "rb");
	png_structp pp;
	png_infop pi;
	if (!f) die("open");
	pp = png_create_read_struct(PNG_LIBPNG_VER_STRING, 0, 0, 0);
	if (!pp) die("png init");
	pi = png_create_info_struct(pp);
	if (!pi) die("png init");
	if (setjmp(png_jmpbuf(pp))) die("png decode");
	png_init_io(pp, f);
	png_read_info(pp, pi);
	im.w = png_get_image_width(pp, pi);
	im.h = png_get_image_height(pp, pi);
	png_set_strip_16(pp);
	png_set_strip_alpha(pp);
	png_set_expand(pp);
	{
		png_bytep *rows = malloc(sizeof *rows * im.h);
		unsigned i;
		im.rgb = malloc((size_t)im.w * im.h * 3);
		if (!rows || !im.rgb) die("oom");
		for (i = 0; i < (unsigned)im.h; i++)
			rows[i] = im.rgb + (size_t)i * im.w * 3;
		png_read_image(pp, rows);
		png_read_end(pp, 0);
		free(rows);
	}
	png_destroy_read_struct(&pp, &pi, 0);
	fclose(f);
	return im;
}

struct jerr { struct jpeg_error_mgr pub; jmp_buf b; };

static void jfail(j_common_ptr c)
{
	struct jerr *e = (struct jerr *)c->err;
	longjmp(e->b, 1);
}

static struct img read_jpg(const char *path)
{
	struct img im = {0, 0, 0};
	struct jpeg_decompress_struct c;
	struct jerr e;
	FILE *f = fopen(path, "rb");
	if (!f) die("open");
	c.err = jpeg_std_error(&e.pub);
	e.pub.error_exit = jfail;
	if (setjmp(e.b)) die("jpeg decode");
	jpeg_create_decompress(&c);
	jpeg_stdio_src(&c, f);
	jpeg_read_header(&c, TRUE);
	c.out_color_space = JCS_RGB;
	jpeg_start_decompress(&c);
	im.w = c.output_width;
	im.h = c.output_height;
	im.rgb = malloc((size_t)im.w * im.h * 3);
	if (!im.rgb) die("oom");
	while (c.output_scanline < c.output_height) {
		JSAMPROW r = im.rgb + (size_t)c.output_scanline * im.w * 3;
		jpeg_read_scanlines(&c, &r, 1);
	}
	jpeg_finish_decompress(&c);
	jpeg_destroy_decompress(&c);
	fclose(f);
	return im;
}

static unsigned long packpx(unsigned r, unsigned g, unsigned b)
{
	unsigned long p = 0;
	p |= ((r >> (8 - vi.red.length)) << vi.red.offset);
	p |= ((g >> (8 - vi.green.length)) << vi.green.offset);
	p |= ((b >> (8 - vi.blue.length)) << vi.blue.offset);
	return p;
}

static void blit(struct img *im)
{
	int dw = vi.xres, dh = vi.yres, bpp = vi.bits_per_pixel / 8;
	int x0, y0, x, y;
	if (bpp != 2 && bpp != 4) die("only 16/32bpp supported");
	if (im->w > dw || im->h > dh) {
		/* fit-to-screen, keep aspect */
		if (im->w * dh > dw * im->h) dh = dw * im->h / im->w;
		else dw = dh * im->w / im->h;
	}
	x0 = (vi.xres - dw) / 2;
	y0 = (vi.yres - dh) / 2;
	for (y = 0; y < dh; y++) {
		int sy = y * im->h / dh;
		for (x = 0; x < dw; x++) {
			int sx = x * im->w / dw;
			unsigned char *s = im->rgb + ((size_t)sy * im->w + sx) * 3;
			unsigned long p = packpx(s[0], s[1], s[2]);
			unsigned char *d = fbmem + ((size_t)(y0 + y) * fi.line_length) + (x0 + x) * bpp;
			if (bpp == 2) {
				d[0] = p & 0xff; d[1] = (p >> 8) & 0xff;
			} else {
				d[0] = p & 0xff; d[1] = (p >> 8) & 0xff;
				d[2] = (p >> 16) & 0xff; d[3] = (p >> 24) & 0xff;
			}
		}
	}
}

static void waitkey(void)
{
	struct termios oldt, rawt;
	char c = 0;
	if (tcgetattr(0, &oldt) != 0) { sleep(5); return; }
	rawt = oldt;
	rawt.c_lflag &= ~(ICANON | ECHO);
	tcsetattr(0, TCSANOW, &rawt);
	read(0, &c, 1);
	tcsetattr(0, TCSANOW, &oldt);
}

int main(int argc, char **argv)
{
	struct img im;
	if (argc != 2) { fprintf(stderr, "usage: bl-fbv <image>\n"); return 1; }
	fb_fd = open("/dev/fb0", O_RDWR);
	if (fb_fd < 0) die("no /dev/fb0 (run mdev first?)");
	if (ioctl(fb_fd, FBIOGET_VSCREENINFO, &vi) ||
	    ioctl(fb_fd, FBIOGET_FSCREENINFO, &fi))
		die("fb ioctl");
	fbsize = fi.smem_len;
	fbmem = mmap(0, fbsize, PROT_READ | PROT_WRITE, MAP_SHARED, fb_fd, 0);
	if (fbmem == MAP_FAILED) die("mmap fb");
	if (has_ext(argv[1], ".png"))
		im = read_png(argv[1]);
	else
		im = read_jpg(argv[1]);
	printf("bl-fbv: %dx%d -> %dx%dx%d\n", im.w, im.h,
	       vi.xres, vi.yres, vi.bits_per_pixel);
	blit(&im);
	waitkey();
	return 0;
}
