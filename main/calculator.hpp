#pragma once
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*calculator_back_cb_t)(void);
void calculator_open(calculator_back_cb_t back);
#ifdef __cplusplus
}
#endif
