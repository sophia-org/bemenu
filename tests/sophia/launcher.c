/* A refusing peer for the real --serve process. No credentials or display. */
#define _DEFAULT_SOURCE 1
#include <errno.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

static char directory[] = "/tmp/bm-role-XXXXXX";
static struct sockaddr_un address = {.sun_family = AF_UNIX};
static pid_t child;

/* Interrupt a blocked accept, read or waitpid so CHECK still reaps the child. */
static void timeout(int number) {(void)number;}

static void cleanup(void)
{
    if (child > 0) {
        kill(child,SIGKILL);
        waitpid(child,NULL,0);
    }
    unlink(address.sun_path);
    rmdir(directory);
}

#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr,"launcher test line %d: %s (errno %d)\n",__LINE__,#test,errno); \
    exit(1); \
} } while (0)

static void receive(int fd, unsigned char *data, size_t size)
{
    while (size) {
        ssize_t n = read(fd,data,size);
        CHECK(n > 0);
        data += n;
        size -= (size_t)n;
    }
}

/* Compare fixed payloads after the SDK's dynamically allocated fids.
 * These tiny 9P2000.L frames all have a one-byte length below 256. */
static unsigned char frame[256];
static void request(int fd, unsigned type, unsigned skip, const char *bytes, size_t count)
{
    receive(fd,frame,7);
    CHECK(frame[0] == 7 + skip + count && !frame[1] && !frame[2] && !frame[3]);
    CHECK(frame[4] == type);
    receive(fd,frame+7,skip+count);
    CHECK(!memcmp(frame+7+skip,bytes,count));
}

static void reply(int fd, unsigned type, const char *bytes, size_t count)
{
    frame[0] = (unsigned char)(7 + count);
    frame[4] = (unsigned char)type;
    memcpy(frame+7,bytes,count);
    CHECK(write(fd,frame,7+count) == (ssize_t)(7+count));
}

#define EXPECT(fd,type,skip,body) request(fd,type,skip,body,sizeof(body)-1)
#define ANSWER(fd,type,body) reply(fd,type,body,sizeof(body)-1)
#define VERSION "\0\040\0\0\010\0" "9P2000.L"
#define NOFID "\377\377\377\377"
#define QID "\0\0\0\0\0\002\0\0\0\0\0\0\0"

static void run(int listener, int deny)
{
    int relay[2], report[2];
    CHECK(!pipe(report));
    CHECK(!socketpair(AF_UNIX,SOCK_STREAM,0,relay));
    char endpoint[sizeof(address.sun_path) + 32], inherited[64];
    snprintf(endpoint,sizeof(endpoint),"SOPHIA_SHELL_9P_SOCKET=%s",address.sun_path);
    snprintf(inherited,sizeof(inherited),"SOPHIA_LAUNCH_AUTH_FD=%d",relay[1]);
    char *const env[] = {endpoint,inherited,NULL};
    char *const args[] = {"./bemenu-sophia","--serve",NULL};
    child = fork();
    CHECK(child >= 0);
    if (!child) {
        close(report[0]);
        if (dup2(report[1],STDERR_FILENO) != STDERR_FILENO) _exit(126);
        close(report[1]);
        close(listener);
        close(relay[0]);
        execve(args[0],args,env);
        _exit(127);
    }
    close(report[1]);
    close(relay[1]);
    int rpc = relay[0];
    int role = accept(listener,NULL,NULL);
    CHECK(role >= 0);
    EXPECT(role,100,0,VERSION);
    ANSWER(role,101,VERSION);
    EXPECT(rpc,100,0,VERSION);
    ANSWER(rpc,101,VERSION);
    EXPECT(rpc,104,4,NOFID "\0\0\026\0sophia-launch-relay-v1" NOFID);
    ANSWER(rpc,105,"\200\0\0\0\0\001\0\0\0\0\0\0\0");
    EXPECT(rpc,110,8,"\001\0\003\0rpc");
    ANSWER(rpc,111,"\001\0" QID);
    EXPECT(rpc,12,4,"\002\0\0\0");
    ANSWER(rpc,13,QID "\0\0\0\0");
    EXPECT(role,102,4,"\005\0shell\010\0launcher" NOFID);
    if (deny) {
        ANSWER(role,7,"\015\0\0\0"); /* Rlerror EACCES */
    } else {
        CHECK(!kill(child,SIGTERM));
    }
    char log[1024] = {0};
    size_t used = 0;
    for (;;) {
        CHECK(used < sizeof(log)-1);
        ssize_t n = read(report[0],log+used,sizeof(log)-1-used);
        CHECK(n >= 0);
        if (!n) break;
        used += (size_t)n;
    }
    close(report[0]);
    int status;
    CHECK(waitpid(child,&status,0) == child);
    child = 0;
    const char *expected = deny ?
        "bemenu_native status=failed stage=service wire=9p code=-1 phase=2 stale=0 epoch=0\n"
        "bemenu_native status=stopped result=1\n" :
        "bemenu_native status=stopped result=0\n";
    if (strcmp(log,expected)) {
        fprintf(stderr,"unexpected launcher output: %s",log);
        exit(1);
    }
    CHECK(WIFEXITED(status) && WEXITSTATUS(status) == deny);
    /* An unauthenticated retry on either stream or a new connection fails. */
    CHECK(read(role,frame,1) == 0 && read(rpc,frame,1) == 0);
    struct pollfd pending = {listener,POLLIN,0};
    CHECK(poll(&pending,1,0) == 0);
    close(role);
    close(rpc);
}

int main(void)
{
    struct sigaction action = {.sa_handler = timeout};
    sigemptyset(&action.sa_mask);
    CHECK(!sigaction(SIGALRM,&action,NULL));
    alarm(20);
    CHECK(mkdtemp(directory));
    CHECK(!atexit(cleanup));
    snprintf(address.sun_path,sizeof(address.sun_path),"%s/s",directory);
    int listener = socket(AF_UNIX,SOCK_STREAM,0);
    CHECK(listener >= 0);
    CHECK(!bind(listener,(struct sockaddr *)&address,sizeof(address)));
    CHECK(!listen(listener,1));
    run(listener,1);
    run(listener,0);
    close(listener);
    puts("Bemenu shell/launcher Tauth refused, no retry, stop passed");
    return 0;
}
