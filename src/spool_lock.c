/* The local mail spool, /var/mail/<user>, locked as mail delivery agents
   lock it: a dot lock (<spool>.lock) where the directory lets us make one,
   and an fcntl lock on the file itself. Mail_Spool reads and empties it in
   between. */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void pause_a_bit(void) {
  struct timespec t = {0, 200 * 1000 * 1000};
  nanosleep(&t, NULL);
}

/* The spool open for reading and writing and locked, or -1: no spool, or
   still locked by someone else after ten seconds. *dotlock is 1 when a dot
   lock was made, to be taken away by gd_spool_unlock. */
int gd_spool_lock(const char *spool, int *dotlock) {
  char lock[PATH_MAX];
  struct flock fl = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
  int fd, tries, busy = 0;

  *dotlock = 0;
  if (snprintf(lock, sizeof lock, "%s.lock", spool) >= (int)sizeof lock) return -1;
  for (tries = 0; tries < 50; ++tries) {
    int l = open(lock, O_WRONLY | O_CREAT | O_EXCL, 0600);
    if (l >= 0) {
      close(l);
      *dotlock = 1;
      break;
    }
    if (errno != EEXIST) { /* a directory we cannot write: fcntl alone */
      busy = 0;
      break;
    }
    busy = 1;
    {
      struct stat st; /* a lock left behind by a crash, over five minutes old */
      if (stat(lock, &st) == 0 && time(NULL) - st.st_mtime > 300) unlink(lock);
    }
    pause_a_bit();
  }
  if (busy && !*dotlock) return -1; /* someone else holds it */

  fd = open(spool, O_RDWR | O_CLOEXEC);
  if (fd < 0) {
    if (*dotlock) unlink(lock);
    *dotlock = 0;
    return -1;
  }
  for (tries = 0; tries < 50; ++tries) {
    if (fcntl(fd, F_SETLK, &fl) == 0) return fd;
    if (errno != EACCES && errno != EAGAIN) break;
    pause_a_bit();
  }
  close(fd);
  if (*dotlock) unlink(lock);
  *dotlock = 0;
  return -1;
}

/* Empties the spool when asked (all of it read and placed), then lets it
   go. Returns -1 if the spool could not be truncated and is still as it
   was, 0 if it was emptied but not flushed to disk, 1 when all went well. */
int gd_spool_unlock(const char *spool, int fd, int dotlock, int empty) {
  char lock[PATH_MAX];
  int state = 1;

  if (empty) {
    if (ftruncate(fd, 0) != 0)
      state = -1;
    else if (fsync(fd) != 0)
      state = 0;
  }
  close(fd); /* the fcntl lock goes with it */
  if (dotlock && snprintf(lock, sizeof lock, "%s.lock", spool) < (int)sizeof lock)
    unlink(lock);
  return state;
}

/* The spool's size, or -1 if there is none. */
long long gd_spool_size(const char *spool) {
  struct stat st;
  if (stat(spool, &st) != 0) return -1;
  return (long long)st.st_size;
}

/* What was written under a directory, on the disk before the spool is
   emptied: the mail must never be in neither place. */
int gd_sync_under(const char *dir) {
  int fd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC), ok;
  if (fd < 0) return 0;
  ok = syncfs(fd) == 0;
  close(fd);
  return ok;
}
