// variants/monocs の machine_*.c・.inc の間の宣言
#pragma once
#include <monocs_gpio.h>
#include "py/obj.h"

extern const mp_obj_type_t machine_pin_type;
mp_obj_t monocs_pin_obj(int pin);           // 番号の Pin
