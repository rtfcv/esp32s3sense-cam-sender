import socket
import cv2
import numpy as np
import queue
import threading

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.bind(("0.0.0.0", 5000))

# Queues (size=1 for lowest latency)
decode_queue = queue.Queue(maxsize=2)
frame_queue  = queue.Queue(maxsize=2)

print("Listening on UDP 5000...")

def queue_put_latest(q, item):
    """Drop oldest item if queue is full, then insert newest."""
    try:
        q.put(item, timeout=0.0)
    except queue.Full:
        try:
            q.get_nowait()   # drop oldest
        except queue.Empty:
            pass
        q.put(item, timeout=0.0)

def io_thread():
    """Read frames from serial and push raw JPEG slices to decode thread."""

    while True:
        data, addr = sock.recvfrom(65535)
        queue_put_latest(decode_queue, data)

def decode_thread():
    """Decode JPEGs and push frames to display queue."""
    while True:
        raw = decode_queue.get()
        frame = cv2.imdecode(
            np.frombuffer(raw, dtype=np.uint8),
            cv2.IMREAD_COLOR
        )
        if frame is not None:
            queue_put_latest(frame_queue, frame)

# Start threads
threading.Thread(target=io_thread, daemon=True).start()
threading.Thread(target=decode_thread, daemon=True).start()

# Display loop
while True:
    try:
        frame = frame_queue.get(timeout=1)
    except queue.Empty:
        continue

    cv2.imshow("ESP32-S3 Stream", frame)
    if cv2.waitKey(1) == 27:  # ESC
        break

sock.close()
cv2.destroyAllWindows()