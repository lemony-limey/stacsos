/* SPDX-License-Identifier: MIT */

/* StACSOS - Kernel
 *
 * Copyright (c) University of St Andrews 2024
 * Tom Spink <tcs6@st-andrews.ac.uk>
 */
#include <stacsos/kernel/debug.h>
#include <stacsos/kernel/fs/filesystem.h>
#include <stacsos/kernel/fs/fs-node.h>

using namespace stacsos::kernel::fs;

fs_node* fs_node::lookup(const char* path)
{
	// dprintf("fs: lookup: %s\n", path);

	// Paths from nodes MUST be relative to that node.
	// i.e., you cannot request the root directory from within another node.
	// Consecutive slashes are not allowed.
	if (path[0] == '/') {
		return nullptr;
	}

	// If we have reached the end of the path return the root node of the filesystem 
	// mounted to this node if one exists. If not, return a handle to the current node.
	if (path[0] == '\0') {
		return mounted_fs_ ? &mounted_fs_->root() : this;
	}

	// If we reach this point, we are not yet at the end of the lookup path.
	// If there is a mount on this node, meaning it's a directory, then look through the directory.
	if (mounted_fs_)
	{
		// dprintf("fs: traversing mount\n");
		return mounted_fs_->root().lookup(path);
	} 
	// Otherwise, this is a leaf node. Check the name to see if this is the target node.
	else 
	{
		// dprintf("fs: resolving child\n");
		char child_name[512];

		int index = 0;
		while (*path && *path != '/') {
			child_name[index++] = *path++;
		}
		child_name[index] = 0;

		auto* child = resolve_child(child_name);
		if (child)
		{
			if (*path == '\0') { return child; }

			// TODO: see if we need to skip the slash
			return child->lookup(++path);
		}
		// This waas not the node we were looking for.
		else
		{
			return nullptr;
		}
	}
}
