/* PSP Debug Bridge: the PROF command; included by cmds.c (uses its send_resp / send_chunk). */

/* a = RC_PROF_*, b and c = its arguments */
static int cmd_prof(const rc_req *q)
{
    union { rc_prof_status st; rc_prof_sample s[64]; rc_prof_thread t[25]; } buf;
    int r, ok, step = q->a == RC_PROF_READ ? sizeof(rc_prof_sample) : sizeof(rc_prof_thread);
    unsigned int first = q->b;
    if (q->a == RC_PROF_STATUS) {
        r = rcProf(RC_PROF_STATUS, 0, 0, &buf, sizeof(buf));
        if (r < 0) return send_resp(r, 0);
        ok = send_resp(0, r);
        return ok == 0 ? tx_send(&buf, r) : ok;
    }
    if (q->a != RC_PROF_READ && q->a != RC_PROF_THREADS)
        return send_resp(rcProf(q->a, q->b, q->c, NULL, 0), 0);
    ok = send_resp(0, RC_LEN_CHUNKED) == 0;
    while (ok) {
        r = rcProf(q->a, first, 0, &buf, q->a == RC_PROF_READ ? sizeof(buf.s) : sizeof(buf.t));
        if (r <= 0) break;
        ok = send_chunk(&buf, r) == 0;
        first += r / step;
    }
    if (ok) ok = send_chunk(NULL, 0) == 0;
    return ok ? 0 : -1;
}
