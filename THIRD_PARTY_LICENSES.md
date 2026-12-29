# Third-party licenses and notices

The [MadodraOverlay MIT license](LICENSE) covers this project's own source. The following components retain their upstream terms. The setup window links to the model and license and requires explicit consent before it downloads files.

## Optional downloads

### PLaMo-3-Translate

Preferred Networks, Inc. distributes these Q4_K_M model weights under the [PLaMo Community License](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF/tree/main/LICENSE). No model weights are bundled. Setup downloads the user's selection directly from Preferred Networks on Hugging Face after consent.

| Model | Official repository | Filename |
| --- | --- | --- |
| 8B | [pfnet/plamo-3-translate-8b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-8b-GGUF) | `plamo-3-translate-8b-Q4_K_M.gguf` |
| 2B | [pfnet/plamo-3-translate-2b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-2b-GGUF) | `plamo-3-translate-2b-Q4_K_M.gguf` |
| 0.8B, also available as a draft | [pfnet/plamo-3-translate-0.8b-GGUF](https://huggingface.co/pfnet/plamo-3-translate-0.8b-GGUF) | `plamo-3-translate-0.8b-Q4_K_M.gguf` |

### NVIDIA CUDA 13 runtime

The NVIDIA DLLs are not bundled. For compatible NVIDIA GPUs (sm_75 or newer with a CUDA 13 capable driver), setup can obtain missing runtime components directly from NVIDIA's Windows x64 PyPI wheels. It extracts only `cudart64_13.dll` from [nvidia-cuda-runtime 13.5.76](https://pypi.org/project/nvidia-cuda-runtime/13.5.76/) and `cublas64_13.dll`, `cublasLt64_13.dll` from [nvidia-cublas 13.11.0.59](https://pypi.org/project/nvidia-cublas/13.11.0.59/). See the [NVIDIA CUDA EULA](https://docs.nvidia.com/cuda/eula/index.html), including Attachment A on redistributable components. The GPU driver and the separate plamo3-fast server are outside this download.

### llama.cpp Vulkan server

The ggml authors provide llama.cpp under the [MIT license](https://github.com/ggml-org/llama.cpp/blob/b13504/LICENSE). No llama.cpp binaries are bundled. Setup can download the [official b13504 release](https://github.com/ggml-org/llama.cpp/releases/tag/b13504) for Windows x64 and extract `llama-server.exe` and its runtime DLLs for Vulkan-capable AMD, Intel and NVIDIA GPUs. The package also contains the LLVM OpenMP runtime (`libomp.dll`). See the [LLVM license and exceptions](https://github.com/llvm/llvm-project/blob/main/openmp/LICENSE.TXT).

## OCR and scene recognition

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
