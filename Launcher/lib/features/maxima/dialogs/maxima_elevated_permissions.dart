import 'package:fluent_ui/fluent_ui.dart';
import 'package:flutter/gestures.dart';
import 'package:kyber_launcher/core/config/colors.dart';
import 'package:kyber_launcher/gen/fonts.gen.dart';
import 'package:kyber_launcher/shared/ui/buttons/button.dart';
import 'package:kyber_launcher/shared/ui/dialog/kyber_dialog.dart';
import 'package:url_launcher/url_launcher_string.dart';

const _kLearnMoreUrl = 'https://kyber.gg/news/game-update-battlefront-2-dec-2026/';

class MaximaElevatedPermissionsDialog extends StatelessWidget {
  const MaximaElevatedPermissionsDialog({
    super.key,
    required this.requiresElevatedPermissions,
  });

  final bool requiresElevatedPermissions;

  @override
  Widget build(BuildContext context) {
    return KyberContentDialog(
      title: const Text('APPLY COMPATIBILITY FIX'),
      constraints: const BoxConstraints(maxWidth: 650, maxHeight: 450),
      content: DefaultTextStyle(
        style: const TextStyle(
          color: kWhiteColor,
          fontFamily: FontFamily.battlefrontUI,
          fontSize: 16,
        ),
        textAlign: .center,
        child: Column(
          crossAxisAlignment: .stretch,
          children: [
            const Text(
              'KYBER needs to apply a compatibility fix because '
              'STAR WARS Battlefront II received an update.',
            ),
            if (requiresElevatedPermissions) ...[
              const SizedBox(height: 20),
              const Text(
                'KYBER will ask for Administrator permission to apply the fix.\n'
                'Otherwise, the game will be unable to start.',
              ),
            ],
            const SizedBox(height: 40),
            const Text.rich(
              TextSpan(
                children: [
                  TextSpan(text: 'Press '),
                  TextSpan(
                    text: 'CONTINUE',
                    style: TextStyle(fontWeight: .bold),
                  ),
                  TextSpan(text: ' below to proceed.'),
                ],
              ),
            ),
            const SizedBox(height: 60),
            Text.rich(
              TextSpan(
                children: [
                  const TextSpan(
                    text:
                        'No files will be modified when the fix is applied.\n',
                  ),
                  const TextSpan(text: 'Learn more: '),
                  TextSpan(
                    text: _kLearnMoreUrl,
                    style: TextStyle(color: kActiveColor),
                    mouseCursor: SystemMouseCursors.click,
                    recognizer: TapGestureRecognizer()
                      ..onTap = () => launchUrlString(_kLearnMoreUrl),
                  ),
                ],
              ),
            ),
          ],
        ),
      ),
      actions: [
        KyberButton(
          text: 'CANCEL',
          onPressed: () => Navigator.of(context).pop(false),
        ),
        KyberButton(
          text: 'CONTINUE',
          onPressed: () => Navigator.of(context).pop(true),
        ),
      ],
    );
  }
}
