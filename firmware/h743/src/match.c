/* Onset -> report pairing. No HAL: see match.h. */
#include "match.h"

#include <string.h>

void lm_open(struct lm *m, uint64_t t_open, int stateful, int cond_now)
{
    memset(m, 0, sizeof(*m));
    m->open = 1;
    m->t_open = t_open;
    m->stateful = (uint8_t)(stateful != 0);
    m->cond_open = (uint8_t)(stateful && cond_now);
}

static void note_loss(struct lm *m, uint64_t t)
{
    if (m->nloss < LM_LOSS) m->loss[m->nloss++] = t;
    else m->loss_overflow = 1;
}

/* a loss known at time t happened at or before t, after the previous report:
 * it can be after the onset only when t > t_onset */
static int loss_after(const struct lm *m, uint64_t from, int bounded, uint64_t to)
{
    if (m->loss_overflow) return 1;
    for (int i = 0; i < m->nloss; i++)
        if (m->loss[i] > from && (!bounded || m->loss[i] <= to)) return 1;
    return 0;
}

void lm_onset(struct lm *m, uint64_t t)
{
    if (!m->open || m->have_onset || t < m->t_open) return;
    m->have_onset = 1;
    m->t_onset = t;
    /* condition just before the onset: the latest report at or before it */
    int cond_pre = m->cond_open;
    for (int i = 0; i < m->npend; i++)
        if (m->pend[i].t <= t && (!m->have_pre || m->pend[i].t >= m->t_pre)) {
            m->t_pre = m->pend[i].t, cond_pre = m->pend[i].cond, m->have_pre = 1;
        }
    m->stale = (uint8_t)(m->stateful && cond_pre);
    /* reports queued ahead of this onset but later in time: earliest match */
    for (int i = 0; i < m->npend; i++)
        if (m->pend[i].t > t && m->pend[i].cond && (!m->matched || m->pend[i].t < m->t_report)) {
            m->matched = 1;
            m->t_report = m->pend[i].t;
        }
    m->npend = 0;
}

int lm_report(struct lm *m, uint64_t t, int cond, int gap)
{
    if (!m->open || m->matched) return 0;
    if (gap) note_loss(m, t);
    if (t < m->t_open) { /* from before the window, handed in late */
        if (m->stateful) m->cond_open = (uint8_t)(cond != 0);
        return 0;
    }
    if (!m->have_onset) {
        if (m->npend < LM_PEND) {
            m->pend[m->npend].t = t;
            m->pend[m->npend].cond = (uint8_t)(cond != 0);
            m->npend++;
        } else { /* keep the newest: drop the oldest */
            memmove(&m->pend[0], &m->pend[1], sizeof(m->pend[0]) * (LM_PEND - 1));
            m->pend[LM_PEND - 1].t = t;
            m->pend[LM_PEND - 1].cond = (uint8_t)(cond != 0);
        }
        return 0;
    }
    if (t <= m->t_onset) { /* before the onset, handed in after it */
        if (m->stateful && (!m->have_pre || t >= m->t_pre)) {
            m->t_pre = t, m->have_pre = 1;
            m->stale = (uint8_t)(cond != 0);
        }
        return 0;
    }
    if (!cond) return 0;
    m->matched = 1;
    m->t_report = t;
    return 1;
}

void lm_lost(struct lm *m, uint64_t t)
{
    if (m->open) note_loss(m, t);
}

int lm_done(const struct lm *m) { return m->open && m->matched; }

void lm_close(struct lm *m, struct lm_result *r)
{
    memset(r, 0, sizeof(*r));
    r->t_open = m->t_open;
    r->have_onset = m->have_onset;
    r->t_onset = m->t_onset;
    r->have_report = m->matched;
    r->t_report = m->t_report;
    if (!m->have_onset) r->flag = LM_NO_ONSET;
    else if (m->stale) r->flag = LM_STALE;
    else if (m->matched) r->flag = loss_after(m, m->t_onset, 1, m->t_report) ? LM_LOST : LM_OK;
    else r->flag = loss_after(m, m->t_onset, 0, 0) ? LM_LOST : LM_NO_REPORT;
    m->open = 0;
}
