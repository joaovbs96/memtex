// SPDX-License-Identifier: Apache-2.0
// Copyright 2025-2026 João Vítor Silva
#pragma once

#if defined(_WIN32)
#if defined(MEMTEX_EXPORTS)
#define MEMTEX_API __declspec(dllexport)
#else
#define MEMTEX_API __declspec(dllimport)
#endif
#else
#define MEMTEX_API __attribute__((visibility("default")))
#endif
