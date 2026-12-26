import { Server, ServerResponse } from 'node:http';
import { Socket } from 'node:net';

// 종료할 때 새 연결을 받지 않아도 이미 열린 연결로는 요청이 계속 들어온다. 반환한 함수를 부르면 그 뒤에 나가는 응답부터
// 연결을 닫겠다고 알려, 클라이언트가 응답을 받지 못할 요청을 보내지 않게 한다.
export function trackConnections(server: Server): () => void {
  // 요청을 이어 보낸 연결은 모두 응답한 뒤에 닫아야 하므로 연결마다 마지막 응답만 기억한다
  const lastResponses = new Map<Socket, ServerResponse>();
  let closing = false;
  server.on('connection', (socket) => {
    socket.once('close', () => lastResponses.delete(socket));
  });
  server.prependListener('request', ({ socket }, response: ServerResponse) => {
    if (closing) response.setHeader('Connection', 'close');
    lastResponses.set(socket, response);
  });
  return () => {
    closing = true;
    for (const response of lastResponses.values()) {
      if (!response.headersSent) response.setHeader('Connection', 'close');
    }
    // 본문 전송이 멈춘 연결은 스스로 끝나지 않으므로 기다리는 시간을 제한한다
    setTimeout(() => server.closeAllConnections(), 5000).unref();
  };
}
