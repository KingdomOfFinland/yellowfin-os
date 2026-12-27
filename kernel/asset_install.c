#include "ftfs.h"
#include "asset_install.h"

extern const u8 _asset_test_bmp_start[];
extern const u8 _asset_test_bmp_end[];
extern const u8 _asset_test_png_start[];
extern const u8 _asset_test_png_end[];
extern const u8 _asset_moonsky_png_start[];
extern const u8 _asset_moonsky_png_end[];
extern const u8 _asset_suncastle_png_start[];
extern const u8 _asset_suncastle_png_end[];
extern const u8 _asset_test_wav_start[];
extern const u8 _asset_test_wav_end[];

/* Copy one embedded file into FTFS as dir/name, creating the directory if needed.
   An already-installed file is left alone. */
static int install_asset(const char *dir, const char *path,
                         const u8 *start, const u8 *end)
{
    u32 size;
    int is_dir;
    int r;

    r = ftfs_stat(path, &size, &is_dir);

    if (r == FTFS_OK)
        return is_dir ? FTFS_ERR_ISDIR : FTFS_OK;

    if (r != FTFS_ERR_NOTFOUND)
        return r;

    r = ftfs_stat(dir, &size, &is_dir);

    if (r == FTFS_OK) {
        if (!is_dir)
            return FTFS_ERR_NOTDIR;
    } else if (r == FTFS_ERR_NOTFOUND) {
        r = ftfs_mkdir(dir);
        if (r != FTFS_OK)
            return r;
    } else {
        return r;
    }

    return ftfs_write_path(path, start, (u32)(end - start));
}

int assets_install_test_png(void)
{
    return install_asset("png", "png/test.png",
                         _asset_test_png_start, _asset_test_png_end);
}

int assets_install_wallpapers(void)
{
    int r;

    r = install_asset("wallpapers", "wallpapers/moonsky.png",
                      _asset_moonsky_png_start, _asset_moonsky_png_end);
    if (r != FTFS_OK)
        return r;

    return install_asset("wallpapers", "wallpapers/suncastle.png",
                         _asset_suncastle_png_start, _asset_suncastle_png_end);
}

int assets_install_music(void)
{
    return install_asset("music", "music/test.wav",
                         _asset_test_wav_start, _asset_test_wav_end);
}

extern const u8 _asset_koala_jpg_start[], _asset_koala_jpg_end[];
extern const u8 _asset_majakka_jpg_start[], _asset_majakka_jpg_end[];

int assets_install_pix(void)
{
    int r = install_asset("pix", "pix/koala.jpg",
                          _asset_koala_jpg_start, _asset_koala_jpg_end);
    if (r != FTFS_OK)
        return r;

    return install_asset("pix", "pix/majakka.jpg",
                         _asset_majakka_jpg_start, _asset_majakka_jpg_end);
}