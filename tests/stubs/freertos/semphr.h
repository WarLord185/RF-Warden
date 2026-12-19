#pragma once
typedef int SemaphoreHandle_t;
/* asserts that the engine never takes its lock twice or gives it back twice */
extern int stub_locked;
static inline SemaphoreHandle_t xSemaphoreCreateMutex(void) { return 1; }
static inline void xSemaphoreTake(SemaphoreHandle_t h, int t) { (void)h; (void)t; assert(!stub_locked); stub_locked = 1; }
static inline void xSemaphoreGive(SemaphoreHandle_t h) { (void)h; assert(stub_locked); stub_locked = 0; }
