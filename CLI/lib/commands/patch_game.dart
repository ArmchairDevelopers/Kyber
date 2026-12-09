import 'dart:io';

import 'package:args/command_runner.dart';
import 'package:kyber_cli/gen/api/maxima.dart';
import 'package:mason_logger/mason_logger.dart';

class PatchGameCommand extends Command<int> {
  PatchGameCommand({required Logger logger}) : _logger = logger {
    argParser
      ..addOption('game-path', abbr: 'g', help: 'The game directory')
      ..addOption(
        'credentials',
        abbr: 'c',
        help: 'EA login (defaults to MAXIMA_CREDENTIALS)',
        valueHelp: 'persona:password',
      );
  }

  @override
  String get description =>
      'Installs the game executable Kyber needs into a game installation';

  @override
  String get name => 'patch_game';

  final Logger _logger;

  @override
  Future<int> run() async {
    final gamePath = argResults?['game-path'] as String?;
    if (gamePath == null || gamePath.isEmpty) {
      _logger.err('game-path is required');
      return ExitCode.usage.code;
    }

    final credentials =
        (argResults?['credentials'] as String?) ??
        Platform.environment['MAXIMA_CREDENTIALS'];

    try {
      await loginFlow(loginOverride: credentials);
      await patchGameExe(gameDir: gamePath);
      return ExitCode.success.code;
    } catch (e) {
      _logger.err('Patching failed: $e');
      return ExitCode.software.code;
    }
  }
}
