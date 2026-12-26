#pragma once
#define PBL_LOG_MODULE_DEFINE(...) struct pbl_log_stub
#define PBL_LOG_MODULE_DECLARE(...) struct pbl_log_stub
#define PBL_LOG_ERR(...) (fprintf(stderr, __VA_ARGS__), fputc('\n', stderr))
#define PBL_LOG_WRN(...) PBL_LOG_ERR(__VA_ARGS__)
#define PBL_LOG_INFO(...) ((void)0)
#define PBL_LOG_DBG(...) ((void)0)
#include <stdio.h>
