#ifndef PS5T_GITHUB_H
#define PS5T_GITHUB_H

#include "../core/util.h"

#define GH_HDR_MAX 6

typedef struct {
    const char *list[GH_HDR_MAX];
    char auth[200];
} gh_headers;

const char *github_api_base(void);
int github_linked(void);
void github_headers(gh_headers *h, const char *accept, int with_auth);
int github_link_submit(void);
int github_token_submit(const char *token);
int github_unlink(void);
int github_renew(int rejected);
void github_note_rejected(const char *body, size_t len);
void github_status_json(sbuf *b);

#endif
