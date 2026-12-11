/*

libdemac - A Monkey's Audio decoder


Copyright (C) Dave Chapman 2007

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program; if not, write to the Free Software
Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110, USA

*/

#ifndef _APE_DECODER_H
#define _APE_DECODER_H

#include <inttypes.h>
#include <stddef.h>
#include "parser.h"

size_t demac_filter_workspace_size(unsigned compression);
void demac_set_filter_workspace(void *workspace);
void demac_set_input_end(const unsigned char *end);
int demac_input_error(void);

void init_frame_decoder(struct ape_ctx_t* ape_ctx,
                        unsigned char* inbuffer, int* firstbyte,
                        int* bytesconsumed);

int decode_chunk(struct ape_ctx_t* ape_ctx,
                 unsigned char* inbuffer, int* firstbyte,
                 int* bytesconsumed,
                 int32_t* decoded0, int32_t* decoded1, 
                 int count);

uint32_t ape_initcrc(void);
uint32_t ape_update_pcm_crc(uint32_t crc, const int32_t *left, const int32_t *right,
                           int count, unsigned bits);
uint32_t ape_finishcrc(uint32_t crc);

#endif
