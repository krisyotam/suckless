/* See LICENSE. Empty string for a prefix, NULL for an unbound key. */
#ifdef __SAFE_C__
const char *_Static _Nullable binding(const char *chord, int ctrl);
#else
const char *binding(const char *chord, int ctrl);
#endif
void keylist(void (*emit)(void *, const char *, const char *, int), void *data);
