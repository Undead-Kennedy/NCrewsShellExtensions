////////////////////////////////////////////////////////////////////////////////////
// Copyright 2023-2024 Nathan C. Crews IV
//
// Redistribution and use in source and binary forms, with or without
// modification, are permitted provided that the following conditions are met:
//
// 1. Redistributions of source code must retain the above copyright notice, this
//    list of conditions and the following disclaimer.
//
// 2. Redistributions in binary form must reproduce the above copyright notice,
//    this list of conditions and the following disclaimer in the documentation
//    and/or other materials provided with the distribution.
//
// 3. Neither the name of the copyright holder nor the names of its
//    contributors may be used to endorse or promote products derived from
//    this software without specific prior written permission.
//
// THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS"
// AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
// IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
// DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE
// FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
// DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
// SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER
// CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY,
// OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
// OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
////////////////////////////////////////////////////////////////////////////////////


#pragma once
#include "priv.h"
#include <initguid.h>

// {0C6D56CF-1C57-4BE1-8736-5A3D02A68187}
DEFINE_GUID(ModelThumbnailGUID, 0xc6d56cf, 0x1c57, 0x4be1, 0x87, 0x36, 0x5a, 0x3d, 0x2, 0xa6, 0x81, 0x87);

// Loaded into Explorer to receive the file path; see source/ModelThumbnailProxy
// {5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D1}
DEFINE_GUID(ModelThumbnailProxyGUID, 0x5b0d6c0e, 0x3e0b, 0x4b57, 0x9a, 0x1d, 0x6c, 0x2f, 0x0e, 0x7b, 0x41, 0xd1);

// ModelThumbnail hosted in a COM surrogate, called by the proxy with a file path
// {5B0D6C0E-3E0B-4B57-9A1D-6C2F0E7B41D2}
DEFINE_GUID(ModelThumbnailServerGUID, 0x5b0d6c0e, 0x3e0b, 0x4b57, 0x9a, 0x1d, 0x6c, 0x2f, 0x0e, 0x7b, 0x41, 0xd2);
