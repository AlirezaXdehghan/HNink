package main

import (
	"os"
	"strconv"
	"syscall"
)

// lowerPriority keeps background downloads from slowing the page being read. Linux sets the
// priority per thread, and threads started later inherit it.
func lowerPriority() {
	tasks, _ := os.ReadDir("/proc/self/task")
	for _, task := range tasks {
		if id, err := strconv.Atoi(task.Name()); err == nil {
			_ = syscall.Setpriority(syscall.PRIO_PROCESS, id, 19)
		}
	}
}
