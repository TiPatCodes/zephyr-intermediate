#include "tracing_ctf.h"
#include <stdint.h>
#include <zephyr/task_wdt/task_wdt.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/tracing/tracing.h>

LOG_MODULE_REGISTER(homework, LOG_LEVEL_INF);

#define STACK_SIZE            2048
#define CONTROL_PRIORITY         4
#define MAINTENANCE_PRIORITY     7
#define EVENT_PERIOD_MS        250
#define MAINTENANCE_LOAD_US  45000
#define DEADLINE_MISS_MS        10

struct control_event {
    uint32_t seq;
    uint32_t ready_ms;
};

K_MSGQ_DEFINE(control_queue, sizeof(struct control_event), 4, 4);
K_SEM_DEFINE(maintenance_start, 0, 1);

/* ================================================================== */
/*  Timer expiry: creates one control event                           */
/* ================================================================== */

static void event_timer_expiry(struct k_timer *timer)
{
    ARG_UNUSED(timer);

    static uint32_t seq;
    struct control_event event = {
        .seq = seq++,
        .ready_ms = k_uptime_get_32(),
    };

    /* Timer expiry runs in interrupt context, so never wait here. */
    int ret = k_msgq_put(&control_queue, &event, K_NO_WAIT);

    if (ret != 0) {
        return;
    }

    /* Both threads become ready when the timer interrupt returns. */
    k_sem_give(&maintenance_start);

    /*Add an application trace event for this sequence. */
    sys_trace_named_event("event messg put [start]", event.seq , k_msgq_num_used_get(&control_queue));
}

K_TIMER_DEFINE(event_timer, event_timer_expiry, NULL);

/* ================================================================== */
/*  Control thread                                                   */
/* ================================================================== */

static void control_fn(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1); ARG_UNUSED(p2); ARG_UNUSED(p3);
    uint32_t count = 0;
    while (true) {
        struct control_event event;
        int ret = k_msgq_get(&control_queue, &event, K_FOREVER);

        if (ret != 0) {
            LOG_ERR("[CONTROL] receive failed: %d", ret);
            continue;
        }
        LOG_INF("[CONTROL] processed seq=%u", event.seq);

        

        /* : Define a response-time guarantee. 
        response time = waiting + scheduler delay + execution time
        we can get the final response time guarantee from 
        [start] and [done] events timestamps from trace report

        Latency is  the "start latency" from timer expiry message put event to control_fn getting message event 
        i.e waiting time + schedule delay part of the total response time.
        */

        /* Fix reasoning.
        >>  As per the "traceout.txt in datab" directory
            Having the priority of control thread as 7 and maintenance thread as 4, the control thread is getting delayed by the maintenance thread which is running at a lower priority.
            This is because the maintenance thread is taking a long time to complete its work (45ms) and is preventing the control thread from running in a timely manner.
            Also based on the timestamp in the traceoutput  the "Response time (difference between [start] and [done])"
            is exactly 45ms which is also the time taken by the maintenance thread to complete its work. 

        >>  Based on traceout.txt in the dataa directory.
            After inversing the priorities of the control and maintenance threads, the control thread is able to run in a timely manner 
            and the response time is reduced 0ms  which is within the required 10ms deadline.
        */

        /* : Measure latency and count every deadline miss. */
        uint32_t latency =  k_uptime_get_32() -  event.ready_ms ;

        if ( latency > DEADLINE_MISS_MS){
            count ++;
        /* : Rate-limit repeated warning messages. */
            LOG_WRN_RATELIMIT("deadline misses count = %u seq = %u latency_ms %u", count, event.seq, latency);
        }

        /* : Add an application trace event for completion. */
        sys_trace_named_event("event messg read [done] ", event.seq , latency);
    }
}

/* ================================================================== */
/*  Background maintenance thread                                    */
/* ================================================================== */

static void maintenance_fn(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1); ARG_UNUSED(p2); ARG_UNUSED(p3);

    while (true) {
        k_sem_take(&maintenance_start, K_FOREVER);

        /* This work is important, but it has no short deadline. */
        k_busy_wait(MAINTENANCE_LOAD_US);
    }
}
/* ================================================================== */
/*  Threads                                                           */
/* ================================================================== */

K_THREAD_DEFINE(control, STACK_SIZE, control_fn,
                NULL, NULL, NULL, CONTROL_PRIORITY, 0, 0);

K_THREAD_DEFINE(maintenance, STACK_SIZE, maintenance_fn,
                NULL, NULL, NULL, MAINTENANCE_PRIORITY, 0, 0);

int main(void)
{
    LOG_INF("=== L6 Homework: Runtime Investigation ===");
    LOG_INF("Control work must start within 10 ms");
    LOG_INF("Inspect, measure, trace, explain, and correct the delay");

    k_timer_start(&event_timer, K_MSEC(500), K_MSEC(EVENT_PERIOD_MS));

    return 0;
}
