#ifndef PS5T_SETUP_H
#define PS5T_SETUP_H

#include "../core/json.h"
#include "../core/util.h"

void setup_json(sbuf *b);
int setup_apply_submit(const jval *o);

#endif
