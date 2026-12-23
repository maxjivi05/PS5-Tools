#ifndef PS5T_SETUP_RULES_H
#define PS5T_SETUP_RULES_H

#include "../core/config.h"
#include "../core/util.h"

typedef enum { KSTUFF_TRUSTED, KSTUFF_UNPROVEN, KSTUFF_TEST } kstuff_trust;

typedef struct {
    int lowest;
    int highest;
    const char *id;
    kstuff_trust trust;
    const char *also[2];
} kstuff_rule;

typedef struct {
    int lowest;
    const char *id;
    const char *name;
} mount_rule;

typedef struct {
    const char *id;
    int kstuff;
    int smp;
} setup_goal;

typedef struct {
    const char *first;
    const char *then;
    int wait_ms;
} setup_order;

extern const setup_order g_setup_order;

const kstuff_rule *setup_kstuff(int firmware);
const mount_rule *setup_mounter(int firmware);
const mount_rule *setup_mounter_other(const mount_rule *r);
int setup_is_early(int firmware);
int setup_smp_fits(int firmware, const char *version);
int setup_kstuff_fits(const kstuff_rule *r, const char *id);
const setup_goal *setup_goal_find(const char *id);
const setup_goal *setup_goals(int *n);
int setup_order_text(const char *text, sbuf *out);
int setup_order_items(autoload_item *items, int n);

#endif
