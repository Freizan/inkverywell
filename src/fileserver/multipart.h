/* multipart.h: streaming multipart/form-data upload handling. */
#ifndef FILESERVER_MULTIPART_H
#define FILESERVER_MULTIPART_H
#include "fsops.h"
#include "http.h"

/* path_hint is the decoded ?path= query value, or NULL. overwrite is either
 * supplied in the query or may come from a form field. On success fills
 * out_json with {"uploaded":[{"name":...,"size":...},...]}. */
int multipart_upload(const fs_config *cfg, http_conn *c, const char *path_hint, int overwrite_hint,
                     int overwrite_given, sbuf *out_json, int *status, char *err, size_t errn);

#endif
