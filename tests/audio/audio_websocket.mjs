export function websocketTransport(url, handlers) {
  const socket = new WebSocket(url);
  socket.binaryType = 'arraybuffer';
  socket.onopen = handlers.open;
  socket.onmessage = event => handlers.frame(event.data);
  socket.onerror = () => handlers.error('WebSocket error');
  socket.onclose = handlers.close;
  return () => {
    socket.onopen = socket.onmessage = socket.onerror = socket.onclose = null;
    socket.close();
  };
}


