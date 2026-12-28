# uart_tcp_server (local copy)

Based on `uart_tcp_server` from https://github.com/nebulous/esphome-uart-link
at commit `9c45e71b2f80982463045a089f944617f835a49b` (MIT, see `LICENSE`).
The YAML options and the bytes on the wire are unchanged. ESP32 only.

Why it is no longer pulled from git (node build 67):

- Upstream never deletes an `AsyncClient`, so every connect to port 23 or
  2373 lost one object for good. Clients are now deleted.
- Clients are deleted only on the `async_tcp` task. The main loop asks for
  a close with `close_requested`; the next poll event carries it out.
- One mutex guards all client state. The `async_tcp` task never holds it
  while calling into TCP or the logger.
- Buffers come from `heap_caps_malloc`. If memory is short the new client
  is refused; upstream aborts the whole node. A client's buffer is freed
  when it leaves.
- Received bytes go straight into the shared RX ring, so there is no RX
  buffer per client.
- A write that does not fit a slow client's queue is dropped whole for
  that client, so the JSONL stream never carries half a line.
- `available_for_write()` reports the room left for the slowest client. One
  that has taken nothing for 2 s is ignored while another is reading.

Known limit: if a peer closes before AsyncTCP has delivered the accept, the
library drops that event and the server never sees the client, so that one
object is still lost. A normal connect and disconnect is not affected.

`tests/test_uart_tcp_server.cpp` runs this code against a fake AsyncTCP.
