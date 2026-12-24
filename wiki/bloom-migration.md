# Moving to screen bloom

Use [screen bloom](bloom.md) through `hacc/effects/post/bloom.h` or `hacc/hacc.h`.
Remove bloom target allocation, light disc submission, replay hooks and blur scenes.
Keep the normal scene waits. Call `hacc_bloom_init` during video setup and
`hacc_bloom_draw` in the translucent list. Reserve seven depths and the vertex budget
listed in the guide. Any depth of field pass needs its own blurred texture.
