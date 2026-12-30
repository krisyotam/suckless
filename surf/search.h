/* MIT. Search and saved URLs. Free returned strings with g_free(). */
#ifdef __SAFE_C__
char *__null_terminated _Owned resolve(const char *_Nullable text);
char *__null_terminated _Owned _Nullable markget(const char *name);
int markset(const char *name, const char *_Nullable url);
void marklist(const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data);
void bookmarklist(const char *_Nullable filter,
    void (*emit)(void *, const char *, const char *), void *data);
#else
char *resolve(const char *text);
char *markget(const char *name);
int markset(const char *name, const char *url);
void marklist(const char *filter,
    void (*emit)(void *, const char *, const char *), void *data);
void bookmarklist(const char *filter,
    void (*emit)(void *, const char *, const char *), void *data);
#endif
int bookmark(const char *url);
void enginelist(void (*emit)(void *, const char *, const char *), void *data);
int unbookmark(const char *url);
