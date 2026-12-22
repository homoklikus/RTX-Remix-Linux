# Driver reports for NVIDIA (drafts, not submitted)

Three separate findings on the NVIDIA Linux driver 620.70.10, each with its own minimal
reproducer, instructions, measurements and environment:

| Report | Finding | Reproducer |
|---|---|---|
| `A1-driver-thread-crash-en.md` | sporadic SIGSEGV in a driver-created thread after device creation | `driver_init_stress.cpp` |
| `A3-device-destroy-leak-en.md` | host memory from ray tracing pipeline compilation kept after `vkDestroyDevice` | `rt_pipeline_leak_repro.cpp` |
| `A7-submit-memory-en.md` | host memory grows with every `vkQueueSubmit` until `vkDestroyDevice` | `vk_gl_interop_repro.c` |

The package builder (`tools/diag/build_nvidia_package.py`) puts each report with its files into
`reports/<id>/`. Classification of all findings: `../nvidia-findings-classification-en.md`.
Nothing is sent without the project owner's approval.
