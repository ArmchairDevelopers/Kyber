import 'dart:async';

import 'package:flutter_bloc/flutter_bloc.dart';
import 'package:grpc/grpc.dart' hide Server;
import 'package:kyber/kyber.dart';
import 'package:kyber_launcher/core/services/app_settings.dart';
import 'package:kyber_launcher/core/services/rich_presence.dart';
import 'package:kyber_launcher/core/services/voip_service.dart';
import 'package:kyber_launcher/features/maxima/models/maxima_game_instance.dart';
import 'package:kyber_launcher/features/server_browser/services/lan_discovery_service.dart';
import 'package:kyber_launcher/injection_container.dart';
import 'package:logging/logging.dart';

class KyberStatusCubit extends Cubit<KyberStatusState> {
  bool joined = false;
  bool _isTicking = false;

  KyberStatusCubit() : super(KyberStatusInitial()) {
    _statusTimer = Timer.periodic(
      const Duration(seconds: 1),
      (_) => unawaited(onTick()),
    );

    _rpcServerTimer = Timer.periodic(const Duration(minutes: 2), (_) async {
      if (isClosed || !sl.isRegistered<MaximaGameInstance>()) {
        return;
      }

      try {
        final info = await sl
            .get<MaximaGameInstance>()
            .clientService
            .commonClient
            .getInfo(
              Empty(),
              options: CallOptions(timeout: const Duration(seconds: 3)),
            );
        if (isClosed) {
          return;
        }

        if (!info.hasServer() && !info.client.hasServerId()) {
          sl.get<RichPresence>().clearPresence();
          return;
        }

        final id = info.hasServer() ? info.server.id : info.client.serverId;
        if (id.isEmpty) {
          // LAN sessions have no online server id to look up.
          return;
        }

        final client = sl.get<KyberGRPCService>();
        final server = await client.serverBrowserClient.getServer(
          ServerRequest(id: id),
        );
        if (isClosed) {
          return;
        }

        final currentState = state;
        if (currentState is KyberStatusHosting) {
          emit(
            KyberStatusHosting(
              serverState: currentState.serverState,
              server: server,
            ),
          );
        } else if (currentState is KyberStatusPlaying) {
          emit(
            KyberStatusPlaying(
              serverState: currentState.serverState,
              server: server,
              joined: joined,
            ),
          );
        } else {
          emit(KyberStatusNormal());
        }

        sl.get<RichPresence>().updatePresenceKyber(info, server);
      } catch (e) {
        _logger.fine('Failed periodic RPC server refresh: $e');
      }
    });
  }

  Future<void> onTick() async {
    if (isClosed || _isTicking) {
      return;
    }

    _isTicking = true;
    try {
      final isRegistered = sl.isRegistered<MaximaGameInstance>();
      if (!isRegistered) {
        final rp = sl.get<RichPresence>();
        if (state is! KyberStatusInitial || rp.started != null) {
          sl.get<RichPresence>().clearPresence();
        }

        joined = false;

        if (sl.isRegistered<LanDiscoveryService>()) {
          sl.get<LanDiscoveryService>().clearHostedServer();
        }

        if (!isClosed && state is! KyberStatusInitial) {
          emit(KyberStatusInitial());
        }
        return;
      }

      final client = sl.get<MaximaGameInstance>();
      final data = await client.clientService.commonClient.getInfo(
        Empty(),
        options: CallOptions(timeout: const Duration(seconds: 3)),
      );
      if (isClosed) {
        return;
      }

      if (data.vivoxInitialized && client.voipSettings == null) {
        sl.get<VoipService>().setGameVoipSettings();
      }

      final isKyber = data.hasClient() || data.hasServer();
      var server = (state is KyberStatusPlaying || state is KyberStatusHosting)
          ? ((state as dynamic).server as Server?)
          : null;
      if (isKyber &&
          (state is KyberStatusInitial ||
              ((state is KyberStatusPlaying || state is KyberStatusHosting) &&
                  (state as dynamic).server == null))) {
        final id = data.hasServer() ? data.server.id : data.client.serverId;
        if (id.isNotEmpty) {
          final grpcClient = sl.get<KyberGRPCService>();
          server = await grpcClient.serverBrowserClient.getServer(
            ServerRequest(id: id),
          );
          if (isClosed) {
            return;
          }
          sl.get<RichPresence>().updatePresenceKyber(data, server);
        }
      }

      if (isClosed) {
        return;
      }

      if (data.hasClient()) {
        if (sl.isRegistered<LanDiscoveryService>()) {
          sl.get<LanDiscoveryService>().clearHostedServer();
        }
        emit(
          KyberStatusPlaying(
            serverState: data.server,
            server: server,
            joined: joined,
          ),
        );
      } else if (data.hasServer()) {
        if (sl.isRegistered<LanDiscoveryService>()) {
          if (data.server.id.isEmpty) {
            sl.get<LanDiscoveryService>().updateHostedServer(
              name: Preferences.hostServer.name,
              map: data.server.levelSetup.map,
              mode: data.server.levelSetup.mode,
              playerCount: data.server.playerList.length,
              maxPlayers: Preferences.hostServer.maxPlayers,
              hasPassword: Preferences.hostServer.password.trim().isNotEmpty,
            );
          } else {
            sl.get<LanDiscoveryService>().clearHostedServer();
          }
        }
        emit(KyberStatusHosting(serverState: data.server, server: server));
      } else {
        if (sl.isRegistered<LanDiscoveryService>()) {
          sl.get<LanDiscoveryService>().clearHostedServer();
        }
        emit(KyberStatusNormal());
      }
    } catch (e) {
      if (e is GrpcError) {
        if (e.code == StatusCode.unavailable ||
            e.code == StatusCode.unknown ||
            e.code == StatusCode.deadlineExceeded ||
            e.code == StatusCode.cancelled) {
          return;
        }

        _logger.severe('GRPC Error: ${e.message}');
        return;
      }

      _logger.fine('Status tick error: $e');
    } finally {
      _isTicking = false;
    }
  }

  final _logger = Logger('status_cubit');

  @override
  Future<void> close() {
    _statusTimer.cancel();
    _rpcServerTimer.cancel();
    return super.close();
  }

  late Timer _statusTimer;
  late Timer _rpcServerTimer;
}

class KyberStatusState {}

class KyberStatusInitial extends KyberStatusState {}

class KyberStatusNormal extends KyberStatusState {}

class KyberStatusPlaying extends KyberStatusState {
  KyberStatusPlaying({
    required this.serverState,
    this.server,
    this.joined = false,
  });

  final ServerState serverState;
  final Server? server;
  final bool joined;
}

class KyberStatusHosting extends KyberStatusState {
  KyberStatusHosting({required this.serverState, this.server});

  final ServerState serverState;
  final Server? server;
}
