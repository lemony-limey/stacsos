/* SPDX-License-Identifier: MIT */

/* StACSOS - Kernel
 *
 * Copyright (c) University of St Andrews 2024
 * Tom Spink <tcs6@st-andrews.ac.uk>
 */
#include <stacsos/elf.h>
#include <stacsos/kernel/arch/core-manager.h>
#include <stacsos/kernel/arch/core.h>
#include <stacsos/kernel/debug.h>
#include <stacsos/kernel/fs/file.h>
#include <stacsos/kernel/fs/vfs.h>
#include <stacsos/kernel/mem/address-space.h>
#include <stacsos/kernel/sched/process-manager.h>
#include <stacsos/kernel/sched/thread.h>

using namespace stacsos;
using namespace stacsos::kernel::sched;
using namespace stacsos::kernel::mem;
using namespace stacsos::kernel::arch;

void process_manager::init() { dprintf("processes: init\n"); }

// There is only 1 kernel process by the sound of things.
// continuation_fn is a function that takes a void pointer and returns nothing
shared_ptr<process> process_manager::create_kernel_process(continuation_fn cfn)
{
	// We are expecting the kernel process to be null initially.
	if (kernel_process_)
	{
		panic("Kernel process already created");
	}

	// Create a new process with kernel privileges initially, and set its first
	// thread to execute the continuation function provided as an argument to
	// this function (create_kernel_process()).
	auto kernel_process = new process(exec_privilege::kernel);
	kernel_process->create_thread((u64)cfn);

	// Active processes are held in shared pointers. why? So it can be stored in the active_processes
	// list and returned from this function. It would be stack allocated if returned from this 
	// function, and thus the returned pointer would be dangling.
	auto kernel_process_ptr = shared_ptr(kernel_process);
	active_processes_.append(kernel_process_ptr);

	// Store this newly created process in the kernel process handle.
	kernel_process_ = kernel_process_ptr;
	return kernel_process_ptr;
}

// Takes a path to a binary (an ELF binary specifically?).
shared_ptr<process> process_manager::create_process(const char* path_to_executable, const char* args)
{
	// Get a handle to the binary from the filesystem. If not found, return null.
	auto* binary = stacsos::kernel::fs::vfs::get().lookup(path_to_executable);
	if (!binary)
	{
		dprintf("pm: binary '%s' not found\n", path_to_executable);
		return nullptr;
	}

	// Indicate binary has been found.
	dprintf("pm: found binary '%s'\n", path_to_executable);

	// Get a shared handle to the file essentially an Rc<FileHandle>.
	auto file = binary->open();
	if (!file)
	{
		dprintf("pm: unable to open binary\n");
		return nullptr;
	}

	// START OF HEADER PARSING

	// Read the binary header into a buffer.
	// Note that pread() seems to return the number of bytes read, but in the case of a file it returns the value
	// passed in as the length argument, which is possibly a shortcut.
	char header_buffer[0x40];
	if (file->pread(header_buffer, 0, sizeof(header_buffer)) != sizeof(header_buffer))
	{
		dprintf("pm: incorrect file size\n");
		return nullptr;
	}

	// Attempt to interpret the file header as that of a 64-bit ELF binary identifier and check if this 
	// is of the correct type.
	if (((const elf_ident_header*)header_buffer)->ei_class != elf_ident_classes::ei_class_64bit)
	{
		dprintf("pm: invalid elf class\n");
		return nullptr;
	}

	// We've checked that we have a 64-bit ELF binary, so get the full header.
	const elf_header<64>* ehdr = (const elf_header<64>*)header_buffer;

	// parse elf file
	// 
	// create process
	// load address space
	// load instructions into memory in the address space
	// the stack pointer (rsp) will point to the start of the instructions when this begins
	// create main thread

	// Create a new user process.
	auto proc = new process(exec_privilege::user);

	// char[<number of program header entries> * <program header entry size>]
	char* program_headers = new char[ehdr->e_phnum * ehdr->e_phentsize];
	// e_phoff is the offset from which the program headers begin.
	file->pread(program_headers, ehdr->e_phoff, ehdr->e_phnum * ehdr->e_phentsize);

	// Iterate over all program headers.
	for (int seg_idx = 0; seg_idx < ehdr->e_phnum; seg_idx++)
	{
		// Handle to current program header.
		const elf_programheader<64>* phdr = ((const elf_programheader<64>*)(program_headers + (seg_idx * ehdr->e_phentsize)));

		// dprintf("hdr %d: type=%d flags=%x off=%lx vaddr=%lx paddr=%lx memsz=%lx filesz=%lx\n", seg_idx, phdr->p_type, phdr->p_flags, phdr->p_offset,
		// phdr->p_vaddr, phdr->p_paddr, phdr->p_memsz, phdr->p_filesz);

		// Check that this is a segment that can be loaded into memory. PT_LOAD = 1.
		if (phdr->p_type == elf_program_header_type::pt_load)
		{
			u64 vaddr_page = phdr->p_vaddr & PAGE_MASK;  // align the address down at page granularity to clear the offset within the page.
			u64 vaddr_page_offset = phdr->p_vaddr & ~PAGE_MASK;  // save only the offset bits.
			u64 size = (phdr->p_memsz + vaddr_page_offset + (PAGE_SIZE - 1)) & PAGE_MASK;  // size is given in bytes of pages.

			// Add the region in which the binary is to be loaded into memory to the process' address space.
			auto rgn = proc->addrspace().add_region(vaddr_page, size, region_flags::all, true);
			if (!rgn)
			{
				panic("unable to add region for segment");
			}

			// rgn->storage
			void* target = (char*)rgn->storage->base_address_ptr() + vaddr_page_offset;
			// dprintf("copy to %p\n", target);
			// The read should not return an error because the memory region has been mapped into the current virtual address space.
			file->pread(target, phdr->p_offset, phdr->p_filesz);
		}
	}

	delete[] program_headers;

	// END OF HEADER PARSING

	// Data page (page size is 0x1000 bytes) is for constants.
	auto data_page = proc->addrspace().alloc_region(0x1000, region_flags::readable, true);
	if (!data_page)
	{
		panic("unable to allocate data page");
	}

	// Copy arguments into process' data page.
	// Why plus 1?
	memops::strncpy((char*)data_page->storage->base_address_ptr(), args, memops::strlen(args) + 1);

	// Thread requires elf header entry and data page base address to be created.
	proc->create_thread(ehdr->e_entry, (void*)data_page->base);

	auto pp = shared_ptr(proc);  // pp = process pointer?
	// process_manager->active_processes_ contains all shared pointers to all currently running processes on the system.
	active_processes_.append(pp);

	// Return the newly created process.
	return pp;
}
