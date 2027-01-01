"""poll sees the bytes TLS already decrypted (services/ssl.c, services/bsd_host.c). Applied to a verified runtime
build copy after toolchain/infinity.py.

The game reads its NEX WebSocket one byte at a time and polls the socket before each read. TLS decrypts a whole record
at once, so the socket is empty while bytes wait in the TLS buffer: each poll then sat out its 100 ms timeout and a
180-byte reply took 18 s. A socket now counts as readable while its TLS connection holds bytes for the game.
"""


def prepare(runtime):
    def edit(relative, old, new):
        path = runtime/relative
        text = path.read_text(encoding='utf-8')
        if text.count(old) != 1:
            raise ValueError(f'TLS poll boundary changed: {relative}: {old[:80]}')
        path.write_text(text.replace(old, new), encoding='utf-8')

    edit('services/bsd.h', 'int bsd_sock_wait(BsdSock *s, bool write, int timeout_ms);',
         'int bsd_sock_wait(BsdSock *s, bool write, int timeout_ms);\n'
         '// Plaintext the socket\'s TLS connection holds for the game (services/ssl.c): it counts as readable.\n'
         'void bsd_sock_set_tls_buffered(BsdSock *s, size_t n);')
    edit('services/bsd_host.c', '    uint8_t *canned;                   // the answer that stands in for the stream (NULL: the real one)',
         '    _Atomic size_t tls_buffered;       // decrypted bytes its TLS connection still holds\n'
         '    uint8_t *canned;                   // the answer that stands in for the stream (NULL: the real one)')
    edit('services/bsd_host.c', 'void bsd_sock_unref(BsdSock *s) {',
         'void bsd_sock_set_tls_buffered(BsdSock *s, size_t n) { s->tls_buffered = n; }\n\nvoid bsd_sock_unref(BsdSock *s) {')
    # Both failures reach mbedTLS as the same internal error. Keep just the operation and OS code.
    for op, marker in (('send', 'if (n >= 0 && !s->t_conn) s->t_conn = plat_now_ns();'),
                       ('recv', 'if (n >= 0) s->bytes_in += (uint64_t)n;')):
        ok = marker + '\n    if (n >= 0) return (int)n;\n'
        edit('services/bsd_host.c', ok + '    return hsock_would_block(hsock_errno()) ? -1 : -2;',
             ok + '    int error = hsock_errno();\n'
             '    if (hsock_would_block(error)) return -1;\n'
             f'    LOG("[ssl] socket {op} failed (host error %d)\\n", error);\n'
             '    return -2;')
    edit('services/bsd_host.c', '''        if (ss[i]) ss[i]->polls++;
''', '''        if (ss[i]) ss[i]->polls++;
        if (ss[i] && !ss[i]->canned && ss[i]->tls_buffered && (p[i].events & POLLIN))
            revents[i] = ev_from_host(POLLIN, events[i]), ready++;
''')
    # A single buffered read needs no host call. For a mixed request, poll once without sleeping
    # and keep the TLS flags even when the host reports no events or an error.
    edit('services/bsd_host.c', '    while (!ready) {', '''    const bool poll_once = ready && (n > 1 || (p[0].events & ~POLLIN));
    if (poll_once) timeout_ms = 0;
    while (!ready || poll_once) {''')
    edit('services/bsd_host.c',
         '                if (ss[i] && p[i].revents) revents[i] = ev_from_host(p[i].revents, events[i]), ready += revents[i] != 0;',
         '''                if (p[i].fd != HSOCK_BAD && p[i].revents) {
                    int16_t extra = ev_from_host(p[i].revents, events[i]);
                    if (!revents[i] && extra) ready++;
                    revents[i] |= extra;
                }''')
    # The count follows every read, starts with what the handshake left buffered, and goes back to 0 when the
    # connection lets go of the socket (freed, or given another one): a socket the game keeps
    # (OPT_DO_NOT_CLOSE_SOCKET) must not stay readable.
    edit('services/ssl.c', '''    if (!peek) memmove(c->peek, c->peek + n, c->npeek - n), c->npeek -= n, c->recvd += n;
''', '''    if (!peek) memmove(c->peek, c->peek + n, c->npeek - n), c->npeek -= n, c->recvd += n;
    if (c->sock) bsd_sock_set_tls_buffered(c->sock, c->npeek + mbedtls_ssl_get_bytes_avail(&c->ssl));
''')
    edit('services/ssl.c', '''    c->done = true;
    const char *alpn''', '''    c->done = true;
    bsd_sock_set_tls_buffered(c->sock, mbedtls_ssl_get_bytes_avail(&c->ssl));
    const char *alpn''')
    edit('services/ssl.c', '''    if (c->sock) bsd_sock_unref(c->sock);
    if (c->ctx) c->ctx->conns--;''', '''    if (c->sock) bsd_sock_set_tls_buffered(c->sock, 0), bsd_sock_unref(c->sock);
    if (c->ctx) c->ctx->conns--;''')
    edit('services/ssl.c', '''        if (c->sock) bsd_sock_unref(c->sock);
        c->sock = sock, c->fd = fd;''', '''        if (c->sock) bsd_sock_set_tls_buffered(c->sock, 0), bsd_sock_unref(c->sock);
        c->sock = sock, c->fd = fd;''')
