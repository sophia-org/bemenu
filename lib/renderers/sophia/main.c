#define _GNU_SOURCE
#include "internal.h"
#include "files.h"
#include "fonts.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static volatile sig_atomic_t stopping;
#ifdef __APPLE__
/* Darwin has no ppoll. Keep both ends open until exit so a stop just
 * before an indefinite poll leaves a readable byte for the service loop. */
static volatile sig_atomic_t wake_writer = -1;
static int wake_reader;

static int private_pipe(int ends[2])
{
    /* Created before starting the font thread. This client never execs. */
    if (pipe(ends)) return -1;
    if (!fcntl(ends[0],F_SETFD,FD_CLOEXEC) && !fcntl(ends[1],F_SETFD,FD_CLOEXEC)) return 0;
    close(ends[0]);
    close(ends[1]);
    return -1;
}

static int prepare_stop(void)
{
    int ends[2];
    if (private_pipe(ends)) return -1;
    int flags = fcntl(ends[1],F_GETFL);
    if (flags < 0 || fcntl(ends[1],F_SETFL,flags | O_NONBLOCK)) {
        close(ends[0]);
        close(ends[1]);
        return -1;
    }
    wake_reader = ends[0];
    wake_writer = ends[1];
    return 0;
}
#else
static int private_pipe(int ends[2]) {return pipe2(ends,O_CLOEXEC);}
#endif

static void stop(int number)
{
    (void)number;
    stopping = 1;
#ifdef __APPLE__
    int saved = errno;
    if (wake_writer >= 0) {
        while (write(wake_writer,"!",1) < 0 && errno == EINTR) {}
    }
    errno = saved;
#endif
}

static bool monotonic(uint64_t *out)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC,&now) || now.tv_sec < 0 ||
        (uint64_t)now.tv_sec > (UINT64_MAX-999)/1000) return false;
    *out = (uint64_t)now.tv_sec*1000+now.tv_nsec/1000000;
    return true;
}

struct native_client {
    struct bm_sophia_files *files;
};
static uint32_t displayed(const struct bm_menu *menu)
{
    const struct native_client *client = menu->userdata;
    if (!client) return 0;
    struct bm_sophia_files_snapshot state;
    return bm_sophia_files_inspect(client->files,&state) ? state.displayed : 0;
}
static struct bm_menu *native_menu(void)
{
    /* Private native entry: no dynamic renderer discovery or stdin catalog.
     * Menu/filtering/Cairo behavior remains the existing libbemenu implementation. */
    static struct bm_renderer renderer = {.api = {.get_displayed_count = displayed}};
    struct bm_menu *menu = calloc(1,sizeof(*menu));
    if (!menu) return NULL;
    menu->renderer = &renderer; menu->dirty = true;
    menu->key_binding = BM_KEY_BINDING_DEFAULT; menu->vim_mode = 'i';
    menu->filter_item = bm_item_new(NULL);
    if (!menu->filter_item || !bm_menu_set_font(menu,NULL)) goto failed;
    for (unsigned i = 0; i < BM_COLOR_LAST; ++i)
        if (!bm_menu_set_color(menu,i,NULL)) goto failed;
    bm_menu_set_lines(menu,4);
    return menu;
failed:
    bm_menu_free(menu); return NULL;
}

/* System font discovery can exceed the entire launch handshake deadline. */
static void *discover_fonts(void *writer)
{
#ifdef __APPLE__
    const char *const directories[] = {"/System/Library/Fonts"};
#else
    const char *const directories[] = {"/usr/share/fonts", "/usr/local/share/fonts"};
#endif
    struct bm_sophia_fonts *fonts = bm_sophia_fonts_new(directories,sizeof(directories)/sizeof(*directories));
    close(*(int *)writer);
    return fonts;
}

/* Session sends SIGKILL 2 s after SIGTERM and a Fontconfig scan cannot be
 * cancelled. Wait for it only until the deadline; any error ends the wait. */
static bool scan_finished(int done, uint64_t deadline)
{
    for (;;) {
        uint64_t now;
        if (!monotonic(&now) || now >= deadline) return false;
        struct pollfd scan = {done,POLLIN,0};
        int ready = poll(&scan,1,(int)(deadline - now));
        if (ready > 0) return true;
        if (ready == 0 || errno != EINTR) return false;
    }
}

static int serve_files(struct bm_menu *menu, const char *path, void **fonts)
{
    struct native_client client = {0};
    uint64_t now;
    if (!monotonic(&now) || bm_sophia_files_new(menu,path,now,&client.files) < 0) {
        fputs("bemenu_native status=failed stage=initialize wire=9p\n",stderr);
        return 1;
    }
    int done[2];
    pthread_t scan;
    if (private_pipe(done)) goto failed;
    /* Only the service thread handles stop signals and reads stopping. */
    sigset_t stop_signals, saved;
    sigemptyset(&stop_signals);
    sigaddset(&stop_signals,SIGTERM);
    sigaddset(&stop_signals,SIGINT);
    int result = 0;
    int error = pthread_sigmask(SIG_BLOCK,&stop_signals,&saved);
    if (!error) {
        error = pthread_create(&scan,NULL,discover_fonts,&done[1]);
        if (pthread_sigmask(SIG_SETMASK,&saved,NULL)) result = 1;
    }
    if (error) {
        close(done[0]);
        close(done[1]);
        goto failed;
    }
    menu->userdata = &client;
    bool announced = false;
    short revents = 0;
    while (!result && !stopping) {
        if (!monotonic(&now)) {result = 1; break;}
        int step = bm_sophia_files_progress(client.files,revents,now,*fonts != NULL);
        struct bm_sophia_files_snapshot state;
        if (!bm_sophia_files_inspect(client.files,&state)) {result = 1; break;}
        if (step < 0) {
            fprintf(stderr,"bemenu_native status=failed stage=service wire=9p code=%d phase=%u stale=%d epoch=%llu\n",
                    step,(unsigned)state.failed,state.session == SOPHIA_SS_STALE,
                    (unsigned long long)state.connection_epoch);
            result = 1; break;
        }
        if (state.native && !announced) {
            fprintf(stderr,"bemenu_native status=negotiated revision=%u epoch=%llu wire=9p\n",state.wire_revision,
                    (unsigned long long)state.connection_epoch);
            announced = true;
        }
        struct pollfd pollers[5];
        int timeout;
        if (bm_sophia_files_poll(client.files,now,&pollers[0],&timeout) < 0) {result = 1; break;}
        bm_sophia_files_relay_poll(client.files,&pollers[1]);
        bm_sophia_files_image_poll(client.files,&pollers[2]);
        pollers[3] = (struct pollfd){done[0],POLLIN,0};
#ifdef __APPLE__
        pollers[4] = (struct pollfd){wake_reader,POLLIN,0};
        int ready = poll(pollers,5,timeout);
        if (ready < 0 && errno != EINTR) {result = 1; break;}
#else
        /* The wait may have no timeout: a stop signal must not land between
         * the check and the wait. Unblocked again after every wait, so a busy
         * descriptor cannot hold one back. */
        struct timespec limit = {timeout/1000,timeout%1000*1000000L};
        if (pthread_sigmask(SIG_BLOCK,&stop_signals,NULL)) {result = 1; break;}
        int ready = stopping ? 0 : ppoll(pollers,4,timeout < 0 ? NULL : &limit,&saved);
        bool failed = ready < 0 && errno != EINTR;
        if (pthread_sigmask(SIG_SETMASK,&saved,NULL) || failed) {result = 1; break;}
#endif
        revents = ready > 0 ? pollers[0].revents : 0;
        if (ready > 0 && pollers[3].revents) {
            close(done[0]);
            done[0] = -1;
            if (pthread_join(scan,fonts) || !*fonts) {
                fputs("bemenu_native status=failed stage=fonts\n",stderr);
                result = 1; break;
            }
        }
    }
    /* The budget starts before disposal, so disposal time counts against it. */
    uint64_t deadline = 0;
    if (monotonic(&deadline)) deadline += 1500;
    bm_sophia_files_dispose(client.files);
    menu->userdata = NULL;
    if (done[0] >= 0) {
        if (!scan_finished(done[0],deadline)) {
            /* shortcut: a scan already inside Fontconfig leaves its
             * /tmp/bemenu-fonts-* directory, as SIGKILL would; create it before
             * the scan starts if that cleanup matters. */
            fprintf(stderr,"bemenu_native status=stopped result=%d fonts=abandoned\n",result);
            _exit(result);
        }
        close(done[0]);
        if (pthread_join(scan,fonts)) result = 1;
    }
    return result;
failed:
    fputs("bemenu_native status=failed stage=fonts\n",stderr);
    bm_sophia_files_dispose(client.files);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1],"--help")) {
        puts("Usage: bemenu-sophia --serve\nRequires Session's SOPHIA_SHELL_9P_SOCKET; persistent native launcher.");
        return 0;
    }
    if (argc != 2 || strcmp(argv[1],"--serve")) {
        fputs("Usage: bemenu-sophia --serve\n",stderr); return 2;
    }
    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGTERM,&action,NULL) || sigaction(SIGINT,&action,NULL)) return 1;
    const char *path = getenv("SOPHIA_SHELL_9P_SOCKET");
    if (getenv("SOPHIA_SHELL_SOCKET") || !path || !*path) {
        fputs("bemenu_native status=failed stage=connect transport=9p_required\n",stderr);
        return 1;
    }
    int relay_fd;
    if (bm_sophia_files_prepare_launch(&relay_fd)) {
        fputs("bemenu_native status=failed stage=authentication\n",stderr);
        return 1;
    }
#ifdef __APPLE__
    if (prepare_stop()) return 1;
#endif
    void *fonts = NULL;
    struct bm_menu *menu = native_menu();
    int result = menu ? serve_files(menu,path,&fonts) : 1;
    if (menu) bm_menu_free(menu);
    if (!bm_sophia_fonts_free(fonts)) result = 1;
    fprintf(stderr,"bemenu_native status=stopped result=%d\n",result);
    return result;
}
