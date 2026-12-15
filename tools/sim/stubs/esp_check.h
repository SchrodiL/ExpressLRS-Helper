#pragma once
#define ESP_RETURN_ON_ERROR(x, tag, fmt, ...) do { if ((x) != 0) return (x); } while (0)
