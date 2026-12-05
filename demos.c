// demos.c - real Linux system calls; every call prints one JSON event line.
// Build: gcc -Wall -o demos demos.c -pthread
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <semaphore.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/mman.h>

#define RET(v) (snprintf(r, sizeof r, "%ld", (long)(v)), r)

static void ev(const char *call, const char *args, const char *ret,
               const char *purpose, const char *kernel) {
    char b[1200];
    int n = snprintf(b, sizeof b,
        "{\"pid\":%d,\"ppid\":%d,\"call\":\"%s\",\"args\":\"%s\",\"ret\":\"%s\","
        "\"purpose\":\"%s\",\"kernel\":\"%s\"}\n",
        getpid(), getppid(), call, args, ret, purpose, kernel);
    write(1, b, n);              // one write() = one atomic line, safe across processes
    usleep(250000);              // slow down so the UI can animate
}

/* ---------- 1. process creation ---------- */
static void demo_process(void) {
    char r[64], a[128];
    ev("getpid", "", RET(getpid()), "Ask the kernel for this process's ID.",
       "Reads pid from the current task_struct.");
    pid_t c = fork();
    if (c < 0) { perror("fork"); exit(1); }
    if (c == 0) {
        ev("fork", "", "0", "Child sees return value 0.",
           "Child is a copy of the parent with its own PID.");
        ev("execlp", "'echo', 'Hello from exec'", "no return",
           "Replace this process image with another program.",
           "Loads the new ELF binary and resets memory, keeping the PID.");
        execlp("echo", "echo", "Hello from the exec'd program", (char *)NULL);
        perror("execlp"); _exit(127);
    }
    snprintf(a, sizeof a, "child=%d", c);
    ev("fork", "", RET(c), "Parent gets the child's PID back.",
       "Allocates a new task_struct, copies page tables (copy-on-write), queues child.");
    int st;
    waitpid(c, &st, 0);
    snprintf(a, sizeof a, "pid=%d", c);
    ev("waitpid", a, RET(WEXITSTATUS(st)), "Block until the child exits and collect its status.",
       "Parent sleeps, child becomes a zombie, kernel reaps it and frees its task_struct.");
}

/* ---------- 2. file operations ---------- */
static void demo_file(void) {
    char r[64], a[200], buf[64];
    const char *path = "/tmp/syscall_demo.txt";
    int fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
    ev("open", "'/tmp/syscall_demo.txt', O_CREAT|O_RDWR, 0644", RET(fd),
       "Open or create a file; returns a file descriptor.",
       "Finds the inode, creates a file object, assigns the lowest free fd.");
    snprintf(a, sizeof a, "fd=%d, 'Hello Kernel', 12", fd);
    ssize_t w = write(fd, "Hello Kernel", 12);
    ev("write", a, RET(w), "Write bytes to the file.",
       "Copies user data into the page cache and marks pages dirty.");
    snprintf(a, sizeof a, "fd=%d, 6, SEEK_SET", fd);
    off_t o = lseek(fd, 6, SEEK_SET);
    ev("lseek", a, RET(o), "Move the file offset.", "Updates the offset in the file object.");
    snprintf(a, sizeof a, "fd=%d, buf, 6", fd);
    ssize_t n = read(fd, buf, 6);
    buf[n > 0 ? n : 0] = 0;
    char rr[96]; snprintf(rr, sizeof rr, "%zd bytes: %s", n, buf);
    ev("read", a, rr, "Read bytes from the current offset.",
       "Copies data from the page cache to the user buffer.");
    struct stat s; fstat(fd, &s);
    snprintf(a, sizeof a, "fd=%d, &st", fd);
    snprintf(rr, sizeof rr, "size=%ld mode=%o inode=%lu", (long)s.st_size, s.st_mode & 0777, (unsigned long)s.st_ino);
    ev("fstat", a, rr, "Read the file's metadata.", "Copies inode fields into struct stat.");
    snprintf(a, sizeof a, "fd=%d", fd);
    ev("close", a, RET(close(fd)), "Release the descriptor.", "Drops the file reference; fd slot becomes free.");
    ev("unlink", "'/tmp/syscall_demo.txt'", RET(unlink(path)), "Delete the file name.",
       "Removes the directory entry; inode freed when no references remain.");
}

/* ---------- 3. synchronization ---------- */
static void demo_sync(void) {
    char r[64], a[128], buf[64];
    int p[2];
    pipe(p);
    snprintf(a, sizeof a, "fds=[%d,%d]", p[0], p[1]);
    ev("pipe", a, "0", "Create a one-way byte channel.", "Allocates a kernel pipe buffer with a read and a write end.");
    sem_t *s = mmap(NULL, sizeof(sem_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    sem_init(s, 1, 0);
    ev("sem_init", "value=0, shared", "0", "Create a semaphore shared between processes.", "Lives in shared memory; uses futex for blocking.");
    pid_t c = fork();
    if (c == 0) {
        ev("sem_wait", "sem", "blocking...", "Wait until the semaphore is above 0.", "futex(FUTEX_WAIT): child is put to sleep.");
        sem_wait(s);
        ev("sem_wait", "sem", "0", "Semaphore signalled, child wakes.", "Scheduler moves child back to runnable.");
        ssize_t n = read(p[0], buf, sizeof buf - 1);
        buf[n > 0 ? n : 0] = 0;
        char rr[96]; snprintf(rr, sizeof rr, "%zd bytes: %s", n, buf);
        ev("read", "pipe read end", rr, "Child reads what the parent sent.", "Copies data out of the pipe buffer.");
        _exit(0);
    }
    usleep(400000);
    ssize_t w = write(p[1], "data from parent", 16);
    ev("write", "pipe write end, 'data from parent'", RET(w), "Parent puts data in the pipe.", "Copies bytes into the pipe buffer.");
    sem_post(s);
    ev("sem_post", "sem", "0", "Increase the semaphore.", "futex(FUTEX_WAKE): wakes the sleeping child.");
    int st; waitpid(c, &st, 0);
    snprintf(a, sizeof a, "pid=%d", c);
    ev("waitpid", a, RET(WEXITSTATUS(st)), "Parent waits for the child to finish.", "Reaps the zombie child.");
}

/* ---------- 4. signals ---------- */
static void handler(int sig) {
    char r[64];
    ev(sig == SIGUSR1 ? "handler(SIGUSR1)" : "handler(SIGALRM)", "", RET(sig),
       "Handler runs because the signal was delivered.",
       "On return to user mode, kernel pushes a signal frame and jumps to the handler.");
}

static void demo_signal(void) {
    char r[64], a[128];
    pid_t c = fork();
    if (c == 0) {
        struct sigaction sa; memset(&sa, 0, sizeof sa);
        sa.sa_handler = handler; sigaction(SIGUSR1, &sa, NULL); sigaction(SIGALRM, &sa, NULL);
        ev("sigaction", "SIGUSR1, SIGALRM, handler", "0", "Register signal handlers.", "Stores handler addresses in the process's signal table.");
        alarm(2);
        ev("alarm", "2", "0", "Ask for SIGALRM in 2 seconds.", "Arms a kernel timer for this process.");
        ev("pause", "", "waiting...", "Sleep until a signal arrives.", "Process state becomes interruptible sleep.");
        pause();
        pause();
        _exit(0);
    }
    sleep(1);
    snprintf(a, sizeof a, "pid=%d, SIGUSR1", c);
    ev("kill", a, RET(kill(c, SIGUSR1)), "Send SIGUSR1 to the child.", "Sets the signal as pending on the child's task_struct and wakes it.");
    int st; waitpid(c, &st, 0);
    snprintf(a, sizeof a, "pid=%d", c);
    ev("waitpid", a, RET(WEXITSTATUS(st)), "Parent collects the child after both signals.", "Reaps the zombie child.");
}

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: demos process|file|sync|signal\n"); return 1; }
    if (!strcmp(argv[1], "process")) demo_process();
    else if (!strcmp(argv[1], "file")) demo_file();
    else if (!strcmp(argv[1], "sync")) demo_sync();
    else if (!strcmp(argv[1], "signal")) demo_signal();
    else { fprintf(stderr, "unknown demo\n"); return 1; }
    return 0;
}
