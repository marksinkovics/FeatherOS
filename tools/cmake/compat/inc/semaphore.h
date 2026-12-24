#ifndef FEATHEROS_CMAKE_SEMAPHORE_H
#define FEATHEROS_CMAKE_SEMAPHORE_H
#include <pthread.h>

typedef struct
{
    pthread_mutex_t mutex;
    pthread_cond_t cond;
    unsigned int value;
} sem_t;

#ifdef __cplusplus
extern "C" {
#endif
int sem_init(sem_t* sem, int shared, unsigned int value);
int sem_destroy(sem_t* sem);
int sem_post(sem_t* sem);
int sem_wait(sem_t* sem);
int sem_trywait(sem_t* sem);
#ifdef __cplusplus
}
#endif
#endif
