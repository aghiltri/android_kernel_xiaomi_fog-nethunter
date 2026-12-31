/*
 * Header file for CPUFreq columbina (ondemand based) governor and related code.
 *
 * Copyright (C) 2016, Intel Corporation
 * Author: Rafael J. Wysocki <rafael.j.wysocki@intel.com>
 * Modifyed: Anomaly-arc <miquu.official@gmail.com>
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License version 2 as
 * published by the Free Software Foundation.
 */

#ifndef _CPUFREQ_COLUMBINA_H
#define _CPUFREQ_COLUMBINA_H

#include <linux/types.h>
#include "cpufreq_governor.h"

struct moon_policy_dbs_info {
	struct policy_dbs_info policy_dbs;
	unsigned int freq_lo;
	unsigned int freq_lo_delay_us;
	unsigned int freq_hi_delay_us;
	unsigned int sample_type:1;
};

static inline struct moon_policy_dbs_info *to_dbs_info(struct policy_dbs_info *policy_dbs)
{
	return container_of(policy_dbs, struct moon_policy_dbs_info, policy_dbs);
}

struct moon_ops {
	unsigned int (*powersave_bias_target)(struct cpufreq_policy *,
			unsigned int, unsigned int);
};

struct moon_dbs_tuners {
	unsigned int powersave_bias;
	unsigned int io_is_busy;
	unsigned int columbina_mode;
	unsigned int down_differential;
};

/* Rust FFI structures - must match #[repr(C)] layout in columbina_core.rs */
struct moon_tuners_input {
	u32 up_threshold;
	u32 down_differential;
	u8 io_is_busy;
	u8 columbina_mode;
	u32 sampling_down_factor;
};

struct moon_decision {
	u32 next_freq;
	u32 updated_load;
	u32 rate_mult;
	u8 action;
};

extern struct moon_decision rust_moon_decide(
	u32 raw_load,
	u32 prev_load,
	u32 cur_freq,
	u32 min_freq,
	u32 max_freq,
	struct moon_tuners_input tuners
);

#endif /* _CPUFREQ_COLUMBINA_H */
