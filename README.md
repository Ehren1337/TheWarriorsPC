# The Warriors PC

This experimental Windows port uses the shared temp-recomp SDK and your original
The Warriors USA retail Xbox disc image.

## Build and play

Build.bat uses the pinned shared SDK under `vendor/temp-recomp`. It also
supports an adjacent shared `temp-recomp` checkout and a kit selected
through `TEMP_RECOMP_SDK`.

1. Put your USA retail `.iso` directly in `ISO/`. Any filename works.
2. Double-click **Build.bat**. The builder checks the required tools and asks for
   the ISO if it needs to extract the matching `default.xbe`.
3. Run **Play The Warriors.bat**. The launcher reads the ISO directly.

Run `Build.bat -CheckOnly -NoInstall` for a read-only requirements and
input check. Add `-Image "ISO\YourDisc.iso"` on a fresh checkout, using your ISO filename.

See [current status](research/STATUS.md) for verified milestones.

## License

The [No-Sale License](LICENSE) allows you to use, fork, modify, and share
covered project code for free. Selling it or charging for access is prohibited.
The SDK and third-party components retain their own licenses.

See the [contribution policy](CONTRIBUTING.md) for outside pull requests.
