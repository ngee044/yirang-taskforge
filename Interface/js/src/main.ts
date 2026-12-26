import 'reflect-metadata';

import { Logger } from '@nestjs/common';
import { NestFactory } from '@nestjs/core';
import { NestExpressApplication } from '@nestjs/platform-express';

import { AppModule } from './app.module';
import { BodyValidationPipe } from './common/body-validation.pipe';
import { trackConnections } from './common/close-connections';
import { DomainExceptionFilter } from './common/domain-exception.filter';
import { loadConfiguration, validateRequired } from './config/configuration';

async function bootstrap(): Promise<void> {
  const config = loadConfiguration();
  validateRequired(config);

  const app = await NestFactory.create<NestExpressApplication>(AppModule, {
    bodyParser: false,
    rawBody: true,
  });
  app.useBodyParser('json', { limit: 65536 });

  app.useGlobalPipes(
    new BodyValidationPipe({
      whitelist: true,
      forbidNonWhitelisted: true,
      transform: true,
    }),
  );
  app.useGlobalFilters(new DomainExceptionFilter());
  app.enableShutdownHooks();
  const closeConnections = trackConnections(app.getHttpServer());
  process.once('SIGINT', closeConnections);
  process.once('SIGTERM', closeConnections);

  await app.listen(config.httpPort);
  Logger.log(`taskforge js interface listening on :${config.httpPort}`, 'Bootstrap');
}

bootstrap().catch((error: unknown) => {
  Logger.error(`bootstrap failed: ${String(error)}`, undefined, 'Bootstrap');
  process.exit(1);
});
