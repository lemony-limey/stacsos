/* SPDX-License-Identifier: MIT */

/* StACSOS - Kernel
 *
 * Copyright (c) University of St Andrews 2024
 * Tom Spink <tcs6@st-andrews.ac.uk>
 */
#pragma once

#include <stacsos/kernel/arch/x86/machine-context.h>
#include <stacsos/memops.h>

namespace stacsos::kernel::arch
{
class core;
}

namespace stacsos::kernel::sched
{
class schedulable_entity; 

// Thread Control Block (a kind of activation context, or execution context?)
struct tcb 
{
	schedulable_entity* entity; // 0x0 - Handle to the thread. Is a pointer.
	stacsos::kernel::arch::x86::machine_context* mcontext; // 0x8 - THIS SHOULD THE ONLY THING THAT CHANGES, AND IS ONLY VALID IN KERNEL SPACE. THE TIMESTAMP STUFF BELOW SHOULD BE IN THREAD.
	u64 cr3; // 0x10  - Indicates the (physical) address of the top level page table.
	u64 kernel_stack;    // 0x18
	u64 user_stack_save; // 0x20  // the previous bottom of the user stack
	// The next 3 values are used for scheduling purposes, but should be moved into the thread instead.
	u64 start_time;	// 0x28
	u64 stop_time;	// 0x30
	u64 run_time;	// 0x38
} __packed;

// Superclass of thread. Represents a unit of work (i.e., a thread) that can be executed when in context.
// A wrapper around a tcb and the core the unit of work is associated with.
class schedulable_entity
{
public:
	schedulable_entity()
		: owning_core_(nullptr)
	{
		memops::bzero(&tcb_, sizeof(tcb_));
	}

	const tcb* get_tcb() const { return &tcb_; }
	tcb* get_tcb() { return &tcb_; }

private:
	arch::core* owning_core_;

protected:
	// Why 16 byte aligned? Is this because it's the same as a stack frame?
	__aligned(16) tcb tcb_;
};
} // namespace stacsos::kernel::sched
