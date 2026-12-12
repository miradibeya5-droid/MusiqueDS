#include <3ds.h>
#include <curl/curl.h>
#include <mpg123.h>
#include <dirent.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DIR_MUSIC "sdmc:/music"
#define MAXF 200
#define BUFSZ (32 * 1024)

static char files[MAXF][256];
static int nfiles, sel;
static char status[128] = "Pret.";
static mpg123_handle *mh;
static ndspWaveBuf wb[2];
static u8 *audio;
static bool playing, paused, audioOk;

static void scan(void) {
    nfiles = 0;
    DIR *d = opendir(DIR_MUSIC);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d)) && nfiles < MAXF) {
        size_t n = strlen(e->d_name);
        if (n > 4 && !strcasecmp(e->d_name + n - 4, ".mp3"))
            snprintf(files[nfiles++], 256, "%s", e->d_name);
    }
    closedir(d);
    if (sel >= nfiles) sel = 0;
}

static void stop(void) {
    if (!playing) return;
    ndspChnWaveBufClear(0);
    mpg123_close(mh);
    playing = paused = false;
}

static void fill(ndspWaveBuf *b) {
    size_t done = 0;
    mpg123_read(mh, (void *)b->data_vaddr, BUFSZ, &done);
    if (!done) return;
    int ch, enc; long rate;
    mpg123_getformat(mh, &rate, &ch, &enc);
    b->nsamples = done / (2 * ch);
    DSP_FlushDataCache(b->data_vaddr, done);
    ndspChnWaveBufAdd(0, b);
}

static void play(const char *name) {
    char path[512];
    long rate; int ch, enc;
    if (!audioOk) { strcpy(status, "Son indisponible (dspfirm.cdc manquant)"); return; }
    stop();
    snprintf(path, sizeof path, DIR_MUSIC "/%s", name);
    if (mpg123_open(mh, path) != MPG123_OK ||
        mpg123_getformat(mh, &rate, &ch, &enc) != MPG123_OK) {
        mpg123_close(mh);
        strcpy(status, "Fichier illisible.");
        return;
    }
    mpg123_format_none(mh);
    mpg123_format(mh, rate, ch, MPG123_ENC_SIGNED_16);
    ndspChnReset(0);
    ndspChnSetRate(0, rate);
    ndspChnSetFormat(0, ch == 2 ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
    playing = true;
    memset(wb, 0, sizeof wb);
    for (int i = 0; i < 2; i++) {
        wb[i].data_vaddr = audio + i * BUFSZ;
        fill(&wb[i]);
    }
    snprintf(status, sizeof status, "Lecture : %.40s", name);
}

static void download(const char *url) {
    char name[128], path[300], part[310];
    const char *s = strrchr(url, '/');
    snprintf(name, 100, "%s", s ? s + 1 : "musique");
    name[strcspn(name, "?#")] = 0;
    for (char *p = name; *p; p++)
        if (strchr("\\:*\"<>|", *p)) *p = '_';
    if (!name[0]) strcpy(name, "musique");
    size_t n = strlen(name);
    if (n < 4 || strcasecmp(name + n - 4, ".mp3")) strcat(name, ".mp3");
    snprintf(path, sizeof path, DIR_MUSIC "/%s", name);
    snprintf(part, sizeof part, "%s.part", path);

    printf("\nTelechargement : %.40s\n", name);
    gfxFlushBuffers(); gfxSwapBuffers();
    FILE *f = fopen(part, "wb");
    CURL *c = curl_easy_init();
    if (!f || !c) {
        if (f) fclose(f);
        if (c) curl_easy_cleanup(c);
        strcpy(status, "Erreur : carte SD ou reseau.");
        return;
    }
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_USERAGENT, "MusiqueDS/1.0");
    curl_easy_setopt(c, CURLOPT_CAINFO, "romfs:/cacert.pem");
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
    CURLcode r = curl_easy_perform(c);
    curl_easy_cleanup(c);
    bool ok = fclose(f) == 0 && r == CURLE_OK;
    if (ok) { remove(path); ok = rename(part, path) == 0; }
    if (!ok) remove(part);
    snprintf(status, sizeof status, "%s",
             ok ? "Telechargement termine." : curl_easy_strerror(r));
}

static void typeLink(void) {
    SwkbdState kb;
    char url[512] = "https://";
    swkbdInit(&kb, SWKBD_TYPE_NORMAL, 2, sizeof url - 1);
    swkbdSetInitialText(&kb, url);
    swkbdSetHintText(&kb, "Lien direct vers un MP3");
    if (swkbdInputText(&kb, url, sizeof url) == SWKBD_BUTTON_CONFIRM) {
        stop();
        download(url);
    }
}

static void downloadList(void) {
    char line[512];
    FILE *f = fopen(DIR_MUSIC "/liens.txt", "r");
    if (!f) { strcpy(status, "Pas de fichier /music/liens.txt"); return; }
    stop();
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n ")] = 0;
        if (!strncmp(line, "http", 4)) download(line);
    }
    fclose(f);
}

static void draw(void) {
    consoleClear();
    printf("=== MusiqueDS ===\n\n");
    int first = sel / 18 * 18;
    for (int i = first; i < nfiles && i < first + 18; i++)
        printf("%c %.46s\n", i == sel ? '>' : ' ', files[i]);
    if (!nfiles) printf("Aucun MP3 dans /music\n");
    printf("\x1b[25;1H%.49s", status);
    printf("\x1b[27;1HA:lire  B:stop  SELECT:pause");
    printf("\x1b[28;1HX:taper un lien  Y:liens.txt  START:quitter");
}

int main(void) {
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    romfsInit();
    mkdir(DIR_MUSIC, 0777);
    u32 *soc = memalign(0x1000, 0x100000);
    if (soc) socInit(soc, 0x100000);
    curl_global_init(CURL_GLOBAL_ALL);
    mpg123_init();
    mh = mpg123_new(NULL, NULL);
    audio = linearAlloc(2 * BUFSZ);
    audioOk = R_SUCCEEDED(ndspInit()) && audio && mh;
    scan();
    draw();

    while (aptMainLoop()) {
        hidScanInput();
        u32 k = hidKeysDown();
        if (k & KEY_START) break;
        if (nfiles && (k & KEY_DOWN)) sel = (sel + 1) % nfiles;
        if (nfiles && (k & KEY_UP)) sel = (sel + nfiles - 1) % nfiles;
        if (nfiles && (k & KEY_A)) play(files[sel]);
        if (k & KEY_B) { stop(); strcpy(status, "Arret."); }
        if (playing && (k & KEY_SELECT)) {
            paused = !paused;
            ndspChnSetPaused(0, paused);
        }
        if (k & KEY_X) { typeLink(); scan(); }
        if (k & KEY_Y) { downloadList(); scan(); }
        if (k) draw();
        if (playing && !paused) {
            for (int i = 0; i < 2; i++)
                if (wb[i].status == NDSP_WBUF_DONE) fill(&wb[i]);
            if (wb[0].status == NDSP_WBUF_DONE && wb[1].status == NDSP_WBUF_DONE) {
                stop();
                strcpy(status, "Morceau termine.");
                draw();
            }
        }
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    }

    stop();
    if (audioOk) ndspExit();
    linearFree(audio);
    mpg123_delete(mh);
    mpg123_exit();
    curl_global_cleanup();
    if (soc) socExit();
    romfsExit();
    gfxExit();
    return 0;
}
