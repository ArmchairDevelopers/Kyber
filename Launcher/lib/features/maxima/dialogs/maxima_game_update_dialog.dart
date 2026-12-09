import 'package:fluent_ui/fluent_ui.dart';
import 'package:kyber_launcher/core/config/colors.dart';
import 'package:kyber_launcher/gen/rust/api/maxima.dart';
import 'package:kyber_launcher/shared/ui/buttons/button.dart';
import 'package:kyber_launcher/shared/ui/dialog/kyber_dialog.dart';

class MaximaGameUpdateDialog extends StatelessWidget {
  const MaximaGameUpdateDialog({required this.gameInfo, super.key});

  final GameInfo gameInfo;

  @override
  Widget build(BuildContext context) {
    const style = TextStyle(color: kWhiteColor, fontSize: 15);

    return KyberContentDialog(
      title: const Text('Game update required'),
      constraints: const BoxConstraints(maxWidth: 650, maxHeight: 400),
      content: Column(
        crossAxisAlignment: CrossAxisAlignment.start,
        children: [
          const Text(
            'Your installed version of STAR WARS™ Battlefront™ II is outdated. '
            'Please update the game to the latest version.',
            style: style,
          ),
          const SizedBox(height: 15),
          Text('Installed version: ${gameInfo.installedVersion}', style: style),
          Text('Latest version: ${gameInfo.latestVersion}', style: style),
        ],
      ),
      actions: [
        KyberButton(text: 'Okay', onPressed: () => Navigator.of(context).pop()),
      ],
    );
  }
}
