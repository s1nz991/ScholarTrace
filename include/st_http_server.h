#ifndef ST_HTTP_SERVER_H
#define ST_HTTP_SERVER_H

#include "st_repository.h"

/* Start the embedded CivetWeb HTTP server serving both compiled static frontend
 * (from `web_dir`) and all `/api/` endpoints on `port` (default 8080).
 * Blocks until SIGINT/SIGTERM is received.
 */
int st_http_server_run(StRepository *repo, const char *web_dir, int port);

#endif /* ST_HTTP_SERVER_H */
