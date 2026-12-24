// What CMake and its bundled libraries call that the C library lacks (see inc/).
#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <wchar.h>

size_t wcslen(const wchar_t* text)
{
    size_t n = 0;
    while (text[n]) n++;
    return n;
}

int wcscmp(const wchar_t* a, const wchar_t* b)
{
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return *a < *b ? -1 : *a > *b;
}

int wcsncmp(const wchar_t* a, const wchar_t* b, size_t count)
{
    for (; count; count--, a++, b++) {
        if (*a != *b) return *a < *b ? -1 : 1;
        if (!*a) break;
    }
    return 0;
}

wchar_t* wcscpy(wchar_t* to, const wchar_t* from)
{
    wchar_t* start = to;
    while ((*to++ = *from++)) {
    }
    return start;
}

wchar_t* wcschr(const wchar_t* text, wchar_t c)
{
    for (;; text++) {
        if (*text == c) return (wchar_t*)text;
        if (!*text) return 0;
    }
}

wchar_t* wmemchr(const wchar_t* text, wchar_t c, size_t count)
{
    for (; count; count--, text++)
        if (*text == c) return (wchar_t*)text;
    return 0;
}

int wmemcmp(const wchar_t* a, const wchar_t* b, size_t count)
{
    for (; count; count--, a++, b++)
        if (*a != *b) return *a < *b ? -1 : 1;
    return 0;
}

wchar_t* wmemcpy(wchar_t* to, const wchar_t* from, size_t count)
{
    return (wchar_t*)memcpy(to, from, count * sizeof(wchar_t));
}

wchar_t* wmemmove(wchar_t* to, const wchar_t* from, size_t count)
{
    return (wchar_t*)memmove(to, from, count * sizeof(wchar_t));
}

wchar_t* wmemset(wchar_t* to, wchar_t c, size_t count)
{
    for (size_t i = 0; i < count; i++) to[i] = c;
    return to;
}

size_t mbrtowc(wchar_t* out, const char* text, size_t count, mbstate_t* state)
{
    static mbstate_t own;
    if (!state) state = &own;
    if (!text) {
        state->state = 0;
        return 0;
    }
    size_t used = 0;
    while (used < count) {
        unsigned char byte = (unsigned char)text[used++];
        if (state->state == 0) {
            if (byte < 0x80) {
                if (out) *out = byte;
                return byte ? used : 0;
            }
            if (byte >= 0xc2 && byte < 0xe0) {
                state->state = 1;
                state->value = byte & 0x1f;
            } else if (byte >= 0xe0 && byte < 0xf0) {
                state->state = 2;
                state->value = byte & 0x0f;
            } else if (byte >= 0xf0 && byte < 0xf5) {
                state->state = 3;
                state->value = byte & 0x07;
            } else {
                errno = EILSEQ;
                return (size_t)-1;
            }
        } else {
            if ((byte & 0xc0) != 0x80) {
                state->state = 0;
                errno = EILSEQ;
                return (size_t)-1;
            }
            state->value = (state->value << 6) | (byte & 0x3f);
            if (--state->state == 0) {
                if (out) *out = (wchar_t)state->value;
                return used;
            }
        }
    }
    return (size_t)-2;
}

size_t wcrtomb(char* out, wchar_t c, mbstate_t* state)
{
    (void)state;
    if (!out) return 1;
    unsigned int v = (unsigned int)c;
    if (v < 0x80) {
        out[0] = (char)v;
        return 1;
    }
    if (v < 0x800) {
        out[0] = (char)(0xc0 | (v >> 6));
        out[1] = (char)(0x80 | (v & 0x3f));
        return 2;
    }
    if (v < 0x10000) {
        out[0] = (char)(0xe0 | (v >> 12));
        out[1] = (char)(0x80 | ((v >> 6) & 0x3f));
        out[2] = (char)(0x80 | (v & 0x3f));
        return 3;
    }
    if (v < 0x110000) {
        out[0] = (char)(0xf0 | (v >> 18));
        out[1] = (char)(0x80 | ((v >> 12) & 0x3f));
        out[2] = (char)(0x80 | ((v >> 6) & 0x3f));
        out[3] = (char)(0x80 | (v & 0x3f));
        return 4;
    }
    errno = EILSEQ;
    return (size_t)-1;
}

size_t mbrlen(const char* text, size_t count, mbstate_t* state)
{
    return mbrtowc(0, text, count, state);
}

int mbsinit(const mbstate_t* state)
{
    return !state || state->state == 0;
}

size_t mbstowcs(wchar_t* to, const char* from, size_t count)
{
    mbstate_t state = {0, 0};
    size_t written = 0;
    for (;;) {
        wchar_t c;
        size_t used = mbrtowc(&c, from, 4, &state);
        if (used == (size_t)-1 || used == (size_t)-2) return (size_t)-1;
        if (used == 0) break;
        if (to) {
            if (written == count) return written;
            to[written] = c;
        }
        written++;
        from += used;
    }
    if (to && written < count) to[written] = 0;
    return written;
}

size_t wcstombs(char* to, const wchar_t* from, size_t count)
{
    size_t written = 0;
    for (; *from; from++) {
        char buffer[4];
        size_t used = wcrtomb(buffer, *from, 0);
        if (used == (size_t)-1) return (size_t)-1;
        if (to) {
            if (written + used > count) return written;
            memcpy(to + written, buffer, used);
        }
        written += used;
    }
    if (to && written < count) to[written] = 0;
    return written;
}

int wcwidth(wchar_t c)
{
    return c == 0 ? 0 : 1;
}

int fgetpos(FILE* file, fpos_t* position)
{
    long at = ftell(file);
    if (at < 0) return -1;
    *position = at;
    return 0;
}

int fsetpos(FILE* file, const fpos_t* position)
{
    return fseek(file, *position, SEEK_SET);
}

int sem_init(sem_t* sem, int shared, unsigned int value)
{
    (void)shared;
    sem->value = value;
    pthread_mutex_init(&sem->mutex, 0);
    pthread_cond_init(&sem->cond, 0);
    return 0;
}

int sem_destroy(sem_t* sem)
{
    pthread_cond_destroy(&sem->cond);
    pthread_mutex_destroy(&sem->mutex);
    return 0;
}

int sem_post(sem_t* sem)
{
    pthread_mutex_lock(&sem->mutex);
    sem->value++;
    pthread_cond_signal(&sem->cond);
    pthread_mutex_unlock(&sem->mutex);
    return 0;
}

int sem_wait(sem_t* sem)
{
    pthread_mutex_lock(&sem->mutex);
    while (sem->value == 0) pthread_cond_wait(&sem->cond, &sem->mutex);
    sem->value--;
    pthread_mutex_unlock(&sem->mutex);
    return 0;
}

int sem_trywait(sem_t* sem)
{
    int result = 0;
    pthread_mutex_lock(&sem->mutex);
    if (sem->value == 0) {
        errno = EAGAIN;
        result = -1;
    } else {
        sem->value--;
    }
    pthread_mutex_unlock(&sem->mutex);
    return result;
}

double difftime(time_t end, time_t start)
{
    return (double)(end - start);
}

int fchdir(int fd)
{
    (void)fd;
    errno = ENOSYS;
    return -1;
}

int ttyname_r(int fd, char* name, size_t size)
{
    (void)fd;
    (void)name;
    (void)size;
    return ENOTTY;
}

int pthread_atfork(void (*prepare)(void), void (*parent)(void), void (*child)(void))
{
    (void)prepare;
    (void)parent;
    (void)child;
    return 0;
}

int getpriority(int which, int who)
{
    (void)which;
    (void)who;
    return 0;
}

int setpriority(int which, int who, int priority)
{
    (void)which;
    (void)who;
    (void)priority;
    errno = ENOSYS;
    return -1;
}

unsigned int if_nametoindex(const char* name)
{
    (void)name;
    return 0;
}

char* if_indextoname(unsigned int index, char* name)
{
    (void)index;
    (void)name;
    errno = ENXIO;
    return 0;
}

int setgroups(size_t count, const gid_t* groups)
{
    (void)count;
    (void)groups;
    errno = ENOSYS;
    return -1;
}

long pathconf(const char* path, int name)
{
    (void)path;
    (void)name;
    return 1024;
}

int scandir(const char* path, struct dirent*** list, int (*filter)(const struct dirent*),
            int (*compare)(const struct dirent**, const struct dirent**))
{
    DIR* directory = opendir(path);
    if (!directory) return -1;
    struct dirent** entries = 0;
    int count = 0;
    int capacity = 0;
    struct dirent* entry;
    while ((entry = readdir(directory))) {
        if (filter && !filter(entry)) continue;
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            struct dirent** grown = realloc(entries, capacity * sizeof(*entries));
            if (!grown) goto fail;
            entries = grown;
        }
        entries[count] = malloc(sizeof(**entries));
        if (!entries[count]) goto fail;
        memcpy(entries[count], entry, sizeof(**entries));
        count++;
    }
    closedir(directory);
    if (compare) qsort(entries, count, sizeof(*entries), (int (*)(const void*, const void*))compare);
    *list = entries;
    return count;
fail:
    for (int i = 0; i < count; i++) free(entries[i]);
    free(entries);
    closedir(directory);
    errno = ENOMEM;
    return -1;
}

int alphasort(const struct dirent** a, const struct dirent** b)
{
    return strcmp((*a)->d_name, (*b)->d_name);
}
