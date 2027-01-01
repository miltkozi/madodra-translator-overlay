# Third-party licenses and notices

The [MadodraOverlay MIT license](LICENSE) covers this project's own source. The following components retain their upstream terms. The setup window links to the model and license and requires explicit consent before it downloads files.

## Bundled Windows runtimes

The OCR directory includes the x64 Microsoft Visual C++ 2022 runtime files msvcp140.dll, msvcp140_1.dll, vcruntime140.dll and vcruntime140_1.dll from Microsoft.VC143.CRT. See the [Visual Studio redistribution list and applicable terms](https://learn.microsoft.com/visualstudio/releases/2022/redistribution). The embedded Python package includes its own two VCRUNTIME files.

**Terms for Microsoft Distributable Code.** These terms apply only to the four Microsoft DLLs listed above and the Microsoft Distributable Code included with Python. Copyright Microsoft Corporation. All rights reserved. End users may use this code as part of the application. Distributors must comply with Microsoft's redistribution requirements and require distributors and external end users to agree to terms protecting the Microsoft Distributable Code at least as much as Microsoft's own terms do. See the [Visual Studio 2022 license terms](https://visualstudio.microsoft.com/license-terms/vs2022-ga-community/) and the Microsoft notice in `runtime/plamo3-fast/python/LICENSE.txt`.

Keep all Microsoft copyright, trademark and patent notices intact. Do not use Microsoft trademarks to name the application or imply Microsoft authorship or endorsement. Do not distribute this code for platforms other than Microsoft operating systems, run-time technologies or application platforms, or include it in malicious, deceptive or unlawful programs. Redistribute it only as part of an application with significant additional functionality. These conditions do not change the licenses of Python or the overlay source code.

### NVIDIA CUDA 13.3 static runtime

The bundled `runtime/plamo3-fast/plamo3_engine.dll` statically incorporates NVIDIA CUDA Runtime 13.3 (`cudart_static.lib`), distributed under the [NVIDIA CUDA 13.3 EULA, including Attachment A](https://docs.nvidia.com/cuda/archive/13.3.0/eula/index.html#attachment-a). The separate CUDA 13 DLL downloads are described below.

### CPython 3.12.10 (PSF License Version 2)

The [Windows embeddable package (64-bit)](https://www.python.org/downloads/release/python-31210/) is included with python312._pth configured for the bundled server and site-packages. The complete upstream license file, including historical and additional notices, is in `runtime/plamo3-fast/python/LICENSE.txt`.

```text
PYTHON SOFTWARE FOUNDATION LICENSE VERSION 2
--------------------------------------------

1. This LICENSE AGREEMENT is between the Python Software Foundation
("PSF"), and the Individual or Organization ("Licensee") accessing and
otherwise using this software ("Python") in source or binary form and
its associated documentation.

2. Subject to the terms and conditions of this License Agreement, PSF hereby
grants Licensee a nonexclusive, royalty-free, world-wide license to reproduce,
analyze, test, perform and/or display publicly, prepare derivative works,
distribute, and otherwise use Python alone or in any derivative version,
provided, however, that PSF's License Agreement and PSF's notice of copyright,
i.e., "Copyright (c) 2001, 2002, 2003, 2004, 2005, 2006, 2007, 2008, 2009, 2010,
2011, 2012, 2013, 2014, 2015, 2016, 2017, 2018, 2019, 2020, 2021, 2022, 2023 Python Software Foundation;
All Rights Reserved" are retained in Python alone or in any derivative version
prepared by Licensee.

3. In the event Licensee prepares a derivative work that is based on
or incorporates Python or any part thereof, and wants to make
the derivative work available to others as provided herein, then
Licensee hereby agrees to include in any such work a brief summary of
the changes made to Python.

4. PSF is making Python available to Licensee on an "AS IS"
basis.  PSF MAKES NO REPRESENTATIONS OR WARRANTIES, EXPRESS OR
IMPLIED.  BY WAY OF EXAMPLE, BUT NOT LIMITATION, PSF MAKES NO AND
DISCLAIMS ANY REPRESENTATION OR WARRANTY OF MERCHANTABILITY OR FITNESS
FOR ANY PARTICULAR PURPOSE OR THAT THE USE OF PYTHON WILL NOT
INFRINGE ANY THIRD PARTY RIGHTS.

5. PSF SHALL NOT BE LIABLE TO LICENSEE OR ANY OTHER USERS OF PYTHON
FOR ANY INCIDENTAL, SPECIAL, OR CONSEQUENTIAL DAMAGES OR LOSS AS
A RESULT OF MODIFYING, DISTRIBUTING, OR OTHERWISE USING PYTHON,
OR ANY DERIVATIVE THEREOF, EVEN IF ADVISED OF THE POSSIBILITY THEREOF.

6. This License Agreement will automatically terminate upon a material
breach of its terms and conditions.

7. Nothing in this License Agreement shall be deemed to create any
relationship of agency, partnership, or joint venture between PSF and
Licensee.  This License Agreement does not grant permission to use PSF
trademarks or trade name in a trademark sense to endorse or promote
products or services of Licensee, or any third party.

8. By copying, installing or otherwise using Python, Licensee
agrees to be bound by the terms and conditions of this License
Agreement.
```

### Expat 2.7.1 (MIT)

The embedded Python XML parser includes [Expat 2.7.1](https://github.com/libexpat/libexpat/blob/R_2_7_1/expat/COPYING).

```text
Copyright (c) 1998-2000 Thai Open Source Software Center Ltd and Clark Cooper
Copyright (c) 2001-2025 Expat maintainers

Permission is hereby granted, free of charge, to any person obtaining
a copy of this software and associated documentation files (the
"Software"), to deal in the Software without restriction, including
without limitation the rights to use, copy, modify, merge, publish,
distribute, sublicense, and/or sell copies of the Software, and to
permit persons to whom the Software is furnished to do so, subject to
the following conditions:

The above copyright notice and this permission notice shall be included
in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.
IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY
CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,
TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE
SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
```

### libmpdec 2.5.1 (BSD-2-Clause)

The embedded Python decimal module includes [libmpdec 2.5.1](https://www.bytereef.org/mpdecimal/download.html). The following notice is from the release archive's LICENSE.txt.

```text
/*
 * Copyright (c) 2008-2020 Stefan Krah. All rights reserved.
 *
 * Redistribution and use in source and binary forms, with or without
 * modification, are permitted provided that the following conditions
 * are met:
 *
 * 1. Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 * 2. Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 * THIS SOFTWARE IS PROVIDED BY THE AUTHOR AND CONTRIBUTORS "AS IS" AND
 * ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE
 * IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE
 * ARE DISCLAIMED.  IN NO EVENT SHALL THE AUTHOR OR CONTRIBUTORS BE LIABLE
 * FOR ANY DIRECT, INDIRECT, INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL
 * DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS
 * OR SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION)
 * HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT
 * LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY
 * OUT OF THE USE OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF
 * SUCH DAMAGE.
 */
```

### Jinja2 3.1.6 and MarkupSafe 3.0.3 (BSD-3-Clause)

The following terms apply to both [Jinja2](https://pypi.org/project/Jinja2/3.1.6/) and [MarkupSafe](https://pypi.org/project/MarkupSafe/3.0.3/), respectively.

```text
Copyright 2007 Pallets (Jinja2)
Copyright 2010 Pallets (MarkupSafe)

Redistribution and use in source and binary forms, with or without
modification, are permitted provided that the following conditions are
met:

1.  Redistributions of source code must retain the above copyright
    notice, this list of conditions and the following disclaimer.

2.  Redistributions in binary form must reproduce the above copyright
    notice, this list of conditions and the following disclaimer in the
    documentation and/or other materials provided with the distribution.

3.  Neither the name of the copyright holder nor the names of its
    contributors may be used to endorse or promote products derived from
    this software without specific prior written permission.

THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS
"AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT
LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED
TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE, DATA, OR
PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF
LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING
NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OF THIS
SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
```

## Optional downloads

### PLaMo-3-Translate

Preferred Networks, Inc. distributes these model weights under the [PLaMo Community License](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF/tree/main/LICENSE). No PLaMo weights are bundled. Setup downloads the user's selection directly from Preferred Networks on Hugging Face after consent.

| Model | Official repository | Filename |
| --- | --- | --- |
| 8B | [pfnet/plamo-3-translate-8b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF) | `plamo-3-translate-8b-Q4_K_M.gguf` |
| 2B | [pfnet/plamo-3-translate-2b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-2b-GGUF) | `plamo-3-translate-2b-Q4_K_M.gguf` |
| 0.8B, also available as a draft | [pfnet/plamo-3-translate-0.8b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-0.8b-GGUF) | `plamo-3-translate-0.8b-Q4_K_M.gguf` |
| 0.8B, Android offline translation | [pfnet/plamo-3-translate-0.8b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-0.8b-GGUF) | `plamo-3-translate-0.8b-Q4_0.gguf` |

### NVIDIA CUDA 13 runtime

The NVIDIA DLLs are not bundled. For compatible NVIDIA GPUs (sm_75, sm_86, sm_89 or sm_120+ with a CUDA 13 capable driver), setup can obtain missing runtime components directly from NVIDIA's Windows x64 PyPI wheels. It extracts only `cudart64_13.dll` from [nvidia-cuda-runtime 13.5.76](https://pypi.org/project/nvidia-cuda-runtime/13.5.76/) and `cublas64_13.dll`, `cublasLt64_13.dll` from [nvidia-cublas 13.11.0.59](https://pypi.org/project/nvidia-cublas/13.11.0.59/). See the [NVIDIA CUDA EULA](https://docs.nvidia.com/cuda/eula/index.html), including Attachment A on redistributable components. The GPU driver and the separate plamo3-fast server are outside this download.

## llama.cpp and ggml

The Windows package does not bundle llama.cpp binaries. Setup can download the [official b13504 release](https://github.com/ggml-org/llama.cpp/releases/tag/b13504) for Windows x64 and extract `llama-server.exe` and its runtime DLLs for Vulkan-capable AMD, Intel and NVIDIA GPUs. The download also contains the LLVM OpenMP runtime (`libomp.dll`). See the [LLVM license and exceptions](https://github.com/llvm/llvm-project/blob/main/openmp/LICENSE.TXT).

The Android APK bundles [llama.cpp and ggml](https://github.com/ggml-org/llama.cpp/tree/2836c22f36f803f83b7bf6804f52f3d8ace96562) shared libraries, including the ARM64 CPU and Hexagon backends and DSP programs. The [upstream license](https://github.com/ggml-org/llama.cpp/blob/2836c22f36f803f83b7bf6804f52f3d8ace96562/LICENSE) is included in the APK as [assets/licenses/llama.cpp-LICENSE.txt](android/app/src/main/assets/licenses/llama.cpp-LICENSE.txt).

```text
MIT License

Copyright (c) 2023-2026 The ggml authors

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## OCR and scene recognition

The Android APK includes ONNX Runtime Android 1.24.3 (MIT) and the modified
PaddleOCR PP-OCRv6 Small detector, recognizer and Japanese dictionary (Apache-2.0).
The [bundled notices](android/app/src/main/assets/ocr_v6_small/) include
`OnnxRuntime.txt`, `ORT-Notices.txt`, `PaddleOCR.txt` and `Model-Changes.txt`.

The optional local OCR distribution keeps its notices in `ocr_gpu/licenses/`. Retain the applicable license texts and change notices when packaging those files.

| Component | Terms and notices |
| --- | --- |
| [PaddleOCR](https://github.com/PaddlePaddle/PaddleOCR/blob/main/LICENSE) PP-OCRv5 and PP-OCRv6 | Apache-2.0. See `PaddleOCR.txt`, `Model-Changes-v5.txt` and `Model-Changes.txt` for the source models, FP16 conversion and Japanese vocabulary changes. |
| [ONNX Runtime](https://github.com/microsoft/onnxruntime/blob/main/LICENSE) | Microsoft Corporation, MIT. See `OnnxRuntime.txt` and `ORT-Notices.txt`. The source checkout includes the C API headers under `src/third_party/ort/`. Their license appears below. |
| [DirectML](https://github.com/microsoft/DirectML) | Microsoft redistributable under the Microsoft DirectML software license terms. See `DirectML.txt` and `DML-Notices.txt`. |
| MobileNetV3-Small, base of `scene_cls.onnx` | The [TorchVision implementation](https://github.com/pytorch/vision/blob/main/LICENSE) uses BSD-3-Clause. The [TensorFlow reference implementation](https://github.com/tensorflow/models/blob/master/research/slim/nets/mobilenet/mobilenet_v3.py) uses Apache-2.0. These implementation licenses do not establish rights to training data. |

## ONNX Runtime header license

```text
MIT License

Copyright (c) Microsoft Corporation

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```
