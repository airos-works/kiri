# air/OS Mobile Kit

The header is Mobile Kit version 3 from the air/OS Haiku fork, distributed
under the MIT license. Pinning the header lets Kiri also build with Haiku
SDKs that predate Mobile Kit.

[Upstream header at 1b43406](https://github.com/airos-works/haiku/blob/1b434062978aed74ffa79a062faaf4d28b8966b5/headers/os/MobileKit.h)

Local change: `TableView::Invoke()` sends a row's message only for
`B_CONTROL_INVOKED`, not again for the selection change, so a tap opens a row
once (upstream fix 610010f56c, until it reaches the SDK).
