/* SPDX-License-Identifier: BSD-2-Clause */
#ifndef _DMA_BUF_PRIVATE_H_
#define _DMA_BUF_PRIVATE_H_
void dma_buf_diagnostic(const char *, unsigned, const char *);
struct dma_fence;
struct dma_fence_array;
struct dma_fence_array *dma_fence_array_pack(unsigned, struct dma_fence **);
#endif
