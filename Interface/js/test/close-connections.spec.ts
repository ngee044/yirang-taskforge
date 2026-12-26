import { once } from 'node:events';
import { Agent, createServer, get, IncomingMessage, Server, ServerResponse } from 'node:http';
import { AddressInfo, connect, Socket } from 'node:net';
import { text } from 'node:stream/consumers';

import { trackConnections } from '../src/common/close-connections';

describe('trackConnections', () => {
  const agent = new Agent({ keepAlive: true, maxSockets: 1 });
  let respond: (response: ServerResponse, clientPort: string) => void;
  let server: Server;
  let closeConnections: () => void;
  let address: { host: string; port: number };

  beforeEach(async () => {
    server = createServer((request, response) =>
      respond(response, String(request.socket.remotePort)),
    );
    closeConnections = trackConnections(server);
    server.listen(0, '127.0.0.1');
    await once(server, 'listening');
    address = { host: '127.0.0.1', port: (server.address() as AddressInfo).port };
  });
  afterEach(() => {
    server.close();
  });
  afterAll(() => agent.destroy());

  it('ends the connection with the response in progress and with every later one', async () => {
    const request = async (): Promise<[string, string | undefined]> => {
      const [response] = (await once(get({ ...address, agent }), 'response')) as [IncomingMessage];
      return [await text(response), response.headers.connection];
    };
    respond = (response, clientPort) => response.end(clientPort);
    const [first, header] = await request();
    expect(header).toBe('keep-alive');

    respond = (response, clientPort) => {
      closeConnections();
      response.end(clientPort);
    };
    expect(await request()).toEqual([first, 'close']);

    respond = (response, clientPort) => response.end(clientPort);
    const [second, later] = await request();
    expect(second).not.toBe(first);
    expect(later).toBe('close');
  });

  describe('with two requests sent ahead on one connection', () => {
    let client: Socket;
    let waiting: ServerResponse[];

    beforeEach(async () => {
      waiting = [];
      const arrived = new Promise<void>((resolve) => {
        respond = (response) => {
          if (waiting.push(response) === 2) resolve();
        };
      });
      client = connect(address.port, address.host);
      client.write('GET / HTTP/1.1\r\nHost: localhost\r\n\r\n'.repeat(2));
      await arrived;
    });

    it('answers both before it ends the connection', async () => {
      closeConnections();
      waiting.forEach((response) => response.end('ok'));
      expect((await text(client)).match(/^Connection: .*$/gm)).toEqual([
        'Connection: keep-alive',
        'Connection: close',
      ]);
    });

    it('forgets both when the connection breaks', async () => {
      const closed = once(waiting[0].socket as Socket, 'close');
      client.destroy();
      await closed;
      closeConnections();
      expect(waiting.map((response) => response.hasHeader('Connection'))).toEqual([false, false]);
    });
  });
});
