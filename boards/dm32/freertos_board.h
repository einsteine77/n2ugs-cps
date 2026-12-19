// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The RadioFoundry Authors
// FreeRTOS settings this radio changes from platform/hrc7000/FreeRTOSConfig.h (read before its defaults)
#ifndef FREERTOS_BOARD_H
#define FREERTOS_BOARD_H

// The RTOS heap holds every task stack and queue. Main RAM is this radio's limit (config.mk), and the platform's 40 KB
// leaves about 13 KB of it unused: the ten tasks' stacks are 22.8 KB (make stack-check), their control blocks about
// 1.1 KB, the FM receive ring 2 KB and the queues and locks about 1.3 KB, 27.3 KB in all, and a zone share send takes
// 1 KB for a moment (core/ui/ui_svc_zone.c). 32.5 KB keeps about 4.2 KB spare at the most, twice the 2 KB
// tests/hil/test_task_stacks.py asks for, and gives the rest to main RAM (the air MTU's 64-burst lists took the last
// 1 KB from 34, the talk permit before keying 0.5 KB from 33). The debug link's tasks view reports the least free since
// start (tasks.heap_min_free)
#if CONFIG_P25 && CONFIG_NXDN && CONFIG_YSF
// W2WFP's display styles draw their own status strip under Home's (dual watch's deepest: make stack-check): the UI
// task gets 256 bytes more, and the heap with it. N2UGS: the UI task 512 bytes more again (its deepest path left it 64
// free), from the GPS task's (platform GPS_TASK_STACK 384 -> 256 words, about 350 bytes deep): the heap is unchanged
#define configTOTAL_HEAP_SIZE	(32 * 1024 + 512 + 256)
#define UI_TASK_STACK_WORDS	744	// N2UGS: +512 B (GPS task's 512 B) for headroom, +192 B for LTO's inlining (make stack-check)
#else
// Smaller digital-mode sets can use larger task frames after LTO.
// Add space for those stacks while keeping the same heap headroom.
#define configTOTAL_HEAP_SIZE	(32 * 1024 + 512 + 1280)
#define START_TASK_STACK	704
#define RADIO_TASK_STACK	832
#define UI_TASK_STACK_WORDS	688
#endif

#endif
