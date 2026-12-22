#ifndef PS5T_INGAME_H
#define PS5T_INGAME_H

#include "../core/json.h"
#include "../core/util.h"

int ingame_start(void);
void ingame_stop(void);
void ingame_json(sbuf *b);
int ingame_apply(const jval *o);

#endif
