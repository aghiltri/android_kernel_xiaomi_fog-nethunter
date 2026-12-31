// SPDX-License-Identifier: GPL-2.0
/*
 * Lullaby I/O Scheduler (Rust-assisted Anxiety fork)
 *
 * Based on Anxiety I/O Scheduler by Tyler Nijmeh <tylernij@gmail.com>
 * Modified: Anomaly-arc <anomaly.4rc@gmail.com>
 */

#include <linux/blkdev.h>
#include <linux/elevator.h>
#include <linux/bio.h>
#include <linux/module.h>
#include <linux/slab.h>
#include <linux/init.h>

/* Batch this many synchronous requests at a time */
#define DEFAULT_SYNC_RATIO	(64)

/* Run each batch this many times */
#define DEFAULT_BATCH_COUNT	(32)

/* Rust FFI Structures & Function */
struct lullaby_io_state {
	uint32_t sync_pending;
	uint32_t async_pending;
	uint8_t sync_ratio;
	uint8_t batch_count;
	uint32_t starved_async;
};

struct lullaby_io_decision {
	uint32_t sync_quota;
	uint32_t async_quota;
	uint32_t next_starved_async;
};

extern struct lullaby_io_decision rust_lullaby_iosched_decide(
	struct lullaby_io_state state
);

struct lullaby_data {
	struct list_head sync_queue;
	struct list_head async_queue;

	uint32_t sync_pending;
	uint32_t async_pending;
	uint32_t starved_async;

	/* Tunables */
	uint8_t sync_ratio;
	uint8_t batch_count;
};

static inline struct request *lullaby_next_entry(struct list_head *queue)
{
	return list_first_entry(queue, struct request, queuelist);
}

static void lullaby_merged_requests(struct request_queue *q, struct request *rq,
		struct request *next)
{
	struct lullaby_data *ldata = q->elevator->elevator_data;

	if (rq_is_sync(next)) {
		if (ldata->sync_pending > 0)
			ldata->sync_pending--;
	} else {
		if (ldata->async_pending > 0)
			ldata->async_pending--;
	}

	list_del_init(&next->queuelist);
}

static inline int __lullaby_dispatch(struct request_queue *q,
		struct request *rq)
{
	struct lullaby_data *ldata = q->elevator->elevator_data;

	if (unlikely(!rq))
		return -EINVAL;

	if (rq_is_sync(rq)) {
		if (ldata->sync_pending > 0)
			ldata->sync_pending--;
	} else {
		if (ldata->async_pending > 0)
			ldata->async_pending--;
	}

	list_del_init(&rq->queuelist);
	elv_dispatch_add_tail(q, rq);

	return 0;
}

static uint16_t lullaby_dispatch_batch(struct request_queue *q)
{
	struct lullaby_data *ldata = q->elevator->elevator_data;
	struct lullaby_io_state state = {
		.sync_pending = ldata->sync_pending,
		.async_pending = ldata->async_pending,
		.sync_ratio = ldata->sync_ratio,
		.batch_count = ldata->batch_count,
		.starved_async = ldata->starved_async,
	};
	struct lullaby_io_decision dec;
	uint32_t i;
	uint16_t dispatched = 0;

	dec = rust_lullaby_iosched_decide(state);
	ldata->starved_async = dec.next_starved_async;

	for (i = 0; i < dec.sync_quota; i++) {
		if (list_empty(&ldata->sync_queue))
			break;

		if (!__lullaby_dispatch(q, lullaby_next_entry(&ldata->sync_queue)))
			dispatched++;
	}

	for (i = 0; i < dec.async_quota; i++) {
		if (list_empty(&ldata->async_queue))
			break;

		if (!__lullaby_dispatch(q, lullaby_next_entry(&ldata->async_queue)))
			dispatched++;
	}

	return dispatched;
}

static uint16_t lullaby_dispatch_drain(struct request_queue *q)
{
	struct lullaby_data *ldata = q->elevator->elevator_data;
	uint16_t dispatched = 0;
	int ret;

	/*
	 * Drain out all of the synchronous requests first,
	 * then drain the asynchronous requests.
	 */
	while (!list_empty(&ldata->sync_queue)) {
		ret = __lullaby_dispatch(q,
			lullaby_next_entry(&ldata->sync_queue));

		if (!ret)
			dispatched++;
	}

	while (!list_empty(&ldata->async_queue)) {
		ret = __lullaby_dispatch(q,
			lullaby_next_entry(&ldata->async_queue));

		if (!ret)
			dispatched++;
	}

	ldata->sync_pending = 0;
	ldata->async_pending = 0;
	ldata->starved_async = 0;

	return dispatched;
}

static int lullaby_dispatch(struct request_queue *q, int force)
{
	/*
	 * When requested by the elevator, a full queue drain can be
	 * performed in one scheduler dispatch.
	 */
	if (unlikely(force))
		return lullaby_dispatch_drain(q);

	return lullaby_dispatch_batch(q);
}

static void lullaby_add_request(struct request_queue *q, struct request *rq)
{
	struct lullaby_data *ldata = q->elevator->elevator_data;

	if (rq_is_sync(rq)) {
		ldata->sync_pending++;
		list_add_tail(&rq->queuelist, &ldata->sync_queue);
	} else {
		ldata->async_pending++;
		list_add_tail(&rq->queuelist, &ldata->async_queue);
	}
}

static int lullaby_init_queue(struct request_queue *q,
		struct elevator_type *elv)
{
	struct lullaby_data *ldata;
	struct elevator_queue *eq = elevator_alloc(q, elv);

	if (!eq)
		return -ENOMEM;

	/* Allocate the data */
	ldata = kmalloc_node(sizeof(*ldata), GFP_KERNEL, q->node);
	if (!ldata) {
		kobject_put(&eq->kobj);
		return -ENOMEM;
	}

	/* Set the elevator data */
	eq->elevator_data = ldata;

	/* Initialize */
	INIT_LIST_HEAD(&ldata->sync_queue);
	INIT_LIST_HEAD(&ldata->async_queue);
	ldata->sync_pending = 0;
	ldata->async_pending = 0;
	ldata->starved_async = 0;
	ldata->sync_ratio = DEFAULT_SYNC_RATIO;
	ldata->batch_count = DEFAULT_BATCH_COUNT;

	/* Set elevator to Lullaby */
	spin_lock_irq(q->queue_lock);
	q->elevator = eq;
	spin_unlock_irq(q->queue_lock);

	return 0;
}

static void lullaby_exit_queue(struct elevator_queue *e)
{
	struct lullaby_data *ldata = e->elevator_data;

	WARN_ON(!list_empty(&ldata->sync_queue));
	WARN_ON(!list_empty(&ldata->async_queue));
	kfree(ldata);
}

/* Sysfs access */
static ssize_t lullaby_sync_ratio_show(struct elevator_queue *e, char *page)
{
	struct lullaby_data *ldata = e->elevator_data;

	return snprintf(page, PAGE_SIZE, "%u\n", ldata->sync_ratio);
}

static ssize_t lullaby_sync_ratio_store(struct elevator_queue *e,
		const char *page, size_t count)
{
	struct lullaby_data *ldata = e->elevator_data;
	int ret;

	ret = kstrtou8(page, 0, &ldata->sync_ratio);
	if (ret < 0)
		return ret;

	return count;
}

static ssize_t lullaby_batch_count_show(struct elevator_queue *e, char *page)
{
	struct lullaby_data *ldata = e->elevator_data;

	return snprintf(page, PAGE_SIZE, "%u\n", ldata->batch_count);
}

static ssize_t lullaby_batch_count_store(struct elevator_queue *e,
		const char *page, size_t count)
{
	struct lullaby_data *ldata = e->elevator_data;
	int ret;

	ret = kstrtou8(page, 0, &ldata->batch_count);
	if (ret < 0)
		return ret;

	if (ldata->batch_count < 1)
		ldata->batch_count = 1;

	return count;
}

static struct elv_fs_entry lullaby_attrs[] = {
	__ATTR(sync_ratio, 0644, lullaby_sync_ratio_show,
		lullaby_sync_ratio_store),
	__ATTR(batch_count, 0644, lullaby_batch_count_show,
		lullaby_batch_count_store),
	__ATTR_NULL
};

static struct elevator_type elevator_lullaby = {
	.ops.sq = {
		.elevator_merge_req_fn	= lullaby_merged_requests,
		.elevator_dispatch_fn	= lullaby_dispatch,
		.elevator_add_req_fn	= lullaby_add_request,
		.elevator_former_req_fn	= elv_rb_former_request,
		.elevator_latter_req_fn	= elv_rb_latter_request,
		.elevator_init_fn	= lullaby_init_queue,
		.elevator_exit_fn	= lullaby_exit_queue,
	},
	.elevator_name = "lullaby",
	.elevator_attrs = lullaby_attrs,
	.elevator_owner = THIS_MODULE,
};

static int __init lullaby_init(void)
{
	return elv_register(&elevator_lullaby);
}

static void __exit lullaby_exit(void)
{
	elv_unregister(&elevator_lullaby);
}

module_init(lullaby_init);
module_exit(lullaby_exit);

MODULE_AUTHOR("Tyler Nijmeh");
MODULE_AUTHOR("Anomaly-arc");
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Lullaby I/O scheduler");
