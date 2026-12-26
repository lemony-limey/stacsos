/* SPDX-License-Identifier: MIT */

/* StACSOS - Kernel
 *
 * Copyright (c) University of St Andrews 2024
 * Tom Spink <tcs6@st-andrews.ac.uk>
 */
#include <stacsos/kernel/arch/core-manager.h>
#include <stacsos/kernel/arch/x86/x86-platform.h>
#include <stacsos/kernel/config.h>
#include <stacsos/kernel/debug.h>
#include <stacsos/kernel/dev/console/physical-console.h>
#include <stacsos/kernel/dev/console/virtual-console.h>
#include <stacsos/kernel/dev/devfs.h>
#include <stacsos/kernel/dev/device-manager.h>
#include <stacsos/kernel/dev/gfx/qemu-stdvga.h>
#include <stacsos/kernel/dev/input/keyboard.h>
#include <stacsos/kernel/dev/misc/cmos-rtc.h>
#include <stacsos/kernel/dev/storage/ahci-storage-device.h>
#include <stacsos/kernel/dev/storage/partitioned-device.h>
#include <stacsos/kernel/dev/tty/terminal.h>
#include <stacsos/kernel/fs/filesystem.h>
#include <stacsos/kernel/fs/vfs.h>
#include <stacsos/kernel/log.h>
#include <stacsos/kernel/mem/memory-manager.h>
#include <stacsos/kernel/sched/process-manager.h>
#include <stacsos/memops.h>

using namespace stacsos::kernel;
using namespace stacsos::kernel::fs;
using namespace stacsos::kernel::dev;
using namespace stacsos::kernel::dev::storage;
using namespace stacsos::kernel::dev::gfx;
using namespace stacsos::kernel::dev::console;
using namespace stacsos::kernel::dev::tty;
using namespace stacsos::kernel::dev::input;
using namespace stacsos::kernel::dev::misc;
using namespace stacsos::kernel::sched;

logger main_logger(logger::root_logger, "main");

static void init_console()
{
	auto & dm = device_manager::get();

	auto rtc = new cmos_rtc(dm.sysbus());
	dm.register_device(*rtc);

	auto kbd = new keyboard(dm.sysbus());
	dm.register_device(*kbd);

	auto phys_console = new physical_console(dm.sysbus(), dm.get_device_by_class<qemu_stdvga>(qemu_stdvga::qemu_stdvga_device_class));

	dm.register_device(*phys_console);

	// Determines whether to enable graphics mode or not.
	const char* console_mode_option = config::get().get_option("console-mode");
	virtual_console_mode console_mode = virtual_console_mode::text;
	if (console_mode_option && stacsos::memops::strcmp(config::get().get_option("console-mode"), "gfx") == 0) {
		console_mode = virtual_console_mode::gfx;
	}

	auto vc0 = new virtual_console(dm.sysbus(), console_mode);
	dm.register_device(*vc0);

	auto tty0 = new terminal(dm.sysbus());
	tty0->attach(*vc0);
	dm.register_device(*tty0);
	dm.add_device_alias(*tty0, "console");

	auto vc1 = new virtual_console(dm.sysbus(), console_mode);
	dm.register_device(*vc1);

	auto tty1 = new terminal(dm.sysbus());
	tty1->attach(*vc1);
	dm.register_device(*tty1);

	tty1->write_line("This is virtual console #2.  The debug logs are here!");

	dprintf_set_console(tty1);
	dprintf("dbg: switched to tty1\n");

	phys_console->add_virtual_console(*vc0);
	phys_console->add_virtual_console(*vc1);

	if (console_mode == virtual_console_mode::gfx)
	{
		// Add an extra virtual console, if in graphics mode.
		auto vc2 = new virtual_console(dm.sysbus(), console_mode);
		dm.register_device(*vc2);
		phys_console->add_virtual_console(*vc2);
	}

	// abort();
}

static void continue_main()
{
	main_logger.log(log_level::info, "now in kernel process");

	// This is where all of the devices in the system are discovered.
	device_manager::get().probe_buses();
	init_console();

	// Mount the root filesystem. VFS (which is the filesystem the user sees) is a static singleton.
	auto* root = vfs::get().lookup("/");
	if (!root)
	{
		panic("unable to acquire fs root");
	}

	// Partition 0 is considered to be a block device?
	auto & dev = device_manager::get().get_device_by_name<partition>("part0");
	// Create filesystem from FAT structure on block device.
	auto* fs = filesystem::create_from_bdev(dev, fs_type_hint::fat);
	if (!fs)
	{
		panic("unable to create filesystem");
	}

	// Root can mount any subclass of filesystem.
	root->mount(*fs);

	// Create device filesystem at /dev by first creating the /dev directory, then mounting a new devfs.
	auto* devfs_dir = vfs::get().lookup("/")->mkdir("dev");
	if (!devfs_dir)
	{
		panic("unable to create directory for devfs");
	}

	// Mount the device filesystem at /dev
	devfs_dir->mount(*new devfs());

	// Create the init process, which shows the terminal and the welcome screen.
	auto init_proc = process_manager::get().create_process("/usr/init", "");
	if (!init_proc) 
	{
		panic("unable to create init process");
	}

	// Start the init process, which is the first process run in userspace.
	main_logger.log(log_level::info, "starting init process");
	init_proc->start();
}

__noreturn void main(const char* cmdline)
{
	debug_helper::get().parse_image();
	stacsos::kernel::config::get().init(cmdline);

	// Initialise the memory manager first, so we can allocate memory.
	main_logger.log(log_level::info, "starting main kernel initialisation");
	stacsos::kernel::mem::memory_manager::get().init();

	// Now, initialise the core manager, which looks after CPU resources.
	// It holds handles for all of the cores in the system, each of which have GDTs, TSSs, IDTs,
	// and loads of other crap, but these have not been initialised yet.
	stacsos::kernel::arch::core_manager::get().init();

	// Next, initialise the VFS.
	stacsos::kernel::fs::vfs::get().init();

	// Initialise the device manager.
	// Device manager will keep track of PCIe devices, once they are detected later on in continue_main().
	stacsos::kernel::dev::device_manager::get().init();
	// Probing the x86 platform looks through ACPI tables.
	// This is also when the x86_core representation of the bootstrap core is created.
	// The IOAPIC is also initialised after finding the base address in here.
	stacsos::kernel::arch::x86::x86_platform::get().probe();  

	// Initialise the process manager, so we can start running threads.
	stacsos::kernel::sched::process_manager::get().init();

	// Create the (one and only, temporary) kernel process, with continue_main() being the entry point, and start it.
	auto kp = stacsos::kernel::sched::process_manager::get().create_kernel_process(continue_main);
	// Marks process as started, all of its' threads as runnable, and triggers the state change hook.
	kp->start();

	main_logger.log(log_level::info, "continuing in kernel process");

	// Tell the core manager to begin executing processes.
	stacsos::kernel::arch::core_manager::get().go();

	// Temporary kernel process starts and is scheduled in. It spins up a userspace process for /usr/init, which
	// is what makes the shell appear.

	// This point is unreachable, as core_manager::go() never returns, despite lacking the annotation.
}
