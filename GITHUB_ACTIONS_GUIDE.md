# GitHub Actions CI/CD Setup Guide

## ✅ What's Been Set Up

You now have an automated cross-platform build system that compiles Replacer for:
- **Linux** (x86_64)
- **Windows** (x64 / MSVC)
- **macOS** (Universal: arm64 + x86_64)

Builds run automatically on GitHub and produce shareable binaries.

---

## 🚀 Quick Start: Push to GitHub

### 1. Create a GitHub Repository

Go to https://github.com/new and create a repository named `Replacer` (or your preferred name).

**Choose:**
- Public (so people can download builds)
- Initialize without README (we have one)
- Do NOT initialize with .gitignore yet

### 2. Add GitHub Remote and Push

```bash
cd /home/samuelburt/Documents/GitHub/Replacer

# Add remote (replace YOUR_USERNAME and YOUR_REPO with your GitHub details)
git remote add origin https://github.com/YOUR_USERNAME/YOUR_REPO.git
git branch -M main
git push -u origin main
```

**Note:** GitHub may ask for a Personal Access Token (PAT). Get one at:
https://github.com/settings/tokens/new (scope: `repo`, `workflow`)

### 3. Watch the Build

After pushing:
1. Go to your repo on GitHub
2. Click the **Actions** tab
3. Watch the workflow run (should take ~5-10 minutes)

---

## 📦 What Gets Built

### On Every Push to `main`:

| Platform | Location | Contents |
|----------|----------|----------|
| **Linux** | Artifacts tab | `replacer_cli`, core library |
| **Windows** | Artifacts tab | `replacer_cli.exe`, VST3, CLAP, Standalone |
| **macOS** | Artifacts tab | `replacer_cli` (universal), VST3, CLAP, Standalone (universal) |

Artifacts are stored for 30 days.

### On Tag Push (Release):

```bash
# When you're ready to release, create a tag:
git tag v1.0.0
git push origin v1.0.0
```

This automatically:
1. ✅ Builds all platforms
2. ✅ Creates a GitHub Release
3. ✅ Uploads all binaries to the Release
4. ✅ People can download from: github.com/YOUR_USERNAME/YOUR_REPO/releases/tag/v1.0.0

---

## 🎯 Typical Workflow

### For Development (Push to main):
```bash
# Make changes
git add .
git commit -m "Add feature X"
git push origin main

# → Automatic builds start
# → Check Actions tab for progress
# → Download artifacts from Actions tab when done
```

### For Release (Tag for public sharing):
```bash
# When ready to release:
git tag v1.0.0
git push origin v1.0.0

# → Automatic builds start
# → GitHub Release created automatically
# → Share the Release link: github.com/YOUR_USERNAME/YOUR_REPO/releases/tag/v1.0.0
```

---

## 📋 Workflow Details

### File: `.github/workflows/build.yml`

**Triggers:**
- ✅ Every push to `main`, `master`, or `develop`
- ✅ Every pull request to those branches
- ✅ Manual trigger via Actions tab (workflow_dispatch)
- ✅ Tag pushes automatically create Releases

**Jobs:**
1. **build-linux** (5-10 min)
   - Installs CMake, build tools
   - Builds CLI tool
   - Runs tests
   - Uploads artifacts

2. **build-windows** (10-15 min)
   - Installs Visual Studio 2022
   - Clones JUCE and clap-juce-extensions
   - Builds CLI, VST3, CLAP, Standalone
   - Uploads 4 separate artifacts

3. **build-macos** (10-15 min)
   - Installs Xcode build tools
   - Clones JUCE and clap-juce-extensions
   - Builds universal binaries (arm64 + x86_64)
   - Builds CLI, VST3, CLAP, Standalone
   - Uploads 4 separate artifacts

4. **create-release** (runs only on tags)
   - Downloads all artifacts
   - Creates GitHub Release
   - Uploads binaries for public download

---

## 🔗 Sharing Builds

### Option A: Share Individual Artifacts (During Development)

After a build finishes:
1. Go to repo → **Actions** tab
2. Click the latest workflow run
3. Scroll down to "Artifacts"
4. Download what you need
5. Share the files directly

### Option B: Share GitHub Release (For Public)

After tagging and pushing:
1. Go to repo → **Releases** tab
2. The release is auto-created with all binaries
3. Share the Release link: `github.com/YOUR_USERNAME/YOUR_REPO/releases/tag/v1.0.0`
4. Users can download from there

### Option C: Share Specific Builds

You can download individual artifacts and re-upload them elsewhere (SourceForge, your website, etc.)

---

## 🛠️ Customizing the Workflow

### Change Build Branches

Edit `.github/workflows/build.yml` line ~6:

```yaml
on:
  push:
    branches: [ main, develop, staging ]  # Add your branch names
```

### Skip Artifact Creation (Save Storage)

If you only want releases, modify the workflow to skip uploads on regular pushes:

```yaml
- name: Upload Linux CLI artifact
  if: startsWith(github.ref, 'refs/tags/')  # Only upload on tags
  uses: actions/upload-artifact@v4
  ...
```

### Change Artifact Retention

Edit `.github/workflows/build.yml` to change how long artifacts are kept:

```yaml
retention-days: 7   # Keep for 7 days (default: 90)
```

---

## ⚙️ Environment Setup (If Needed)

The workflow handles everything automatically, but if builds fail:

### Windows Build Fails
- Ensure `C:\Program Files\Git` exists (GitHub provides it)
- JUCE and clap-juce-extensions are cloned fresh each time (no prerequisites needed)

### macOS Build Fails
- Xcode command-line tools are pre-installed on `macos-latest`
- If issues persist, try updating brew: `brew update`

### Linux Build Fails
- Ubuntu is a fresh environment each time
- If CMake errors occur, check `CMakeLists.txt` compatibility

---

## 📊 Monitoring Builds

### Real-Time Logs
1. Go to repo → **Actions** tab
2. Click the workflow run
3. Click the job (build-linux, build-windows, build-macos)
4. See real-time build output

### Failed Builds
If a build fails:
1. Click the failed job
2. Scroll to the error
3. Common issues:
   - **Missing dependency**: Add to the workflow's install step
   - **Path issues**: Check CMake `-S` / `-B` paths
   - **Compiler error**: Likely a code issue, fix locally and push again

### Success Emails
GitHub can email you when builds fail (not on success by default)

---

## 🎉 You're All Set!

Your Replacer project is now:
- ✅ Automatically built on every push
- ✅ Cross-platform (Linux, Windows, macOS)
- ✅ Shareable via GitHub Releases
- ✅ Ready for distribution

**Next Steps:**
1. Push to GitHub (see "Quick Start" above)
2. Watch the first build run
3. Download and test the binaries
4. Create a tag when ready to release
5. Share the GitHub Release link

---

## 🔗 Useful Links

- **GitHub Actions Docs**: https://docs.github.com/en/actions
- **GitHub Releases**: https://docs.github.com/en/repositories/releasing-projects-on-github/about-releases
- **Personal Access Tokens**: https://github.com/settings/tokens/new
- **Your Repo Actions Tab**: Will be at `https://github.com/YOUR_USERNAME/YOUR_REPO/actions`

---

## ❓ Common Questions

**Q: Does GitHub limit free builds?**
A: Yes, free tier gets 2000 build minutes/month. Each build takes ~10-15 minutes, so you get ~100-150 builds/month. Plenty for development!

**Q: Can I cancel a running build?**
A: Yes! Go to Actions tab → Click the running workflow → "Cancel workflow"

**Q: Do I need to pay for artifacts?**
A: No, artifacts are free and stored for 30 days (or 7 if you change retention-days)

**Q: Can I trigger a build manually?**
A: Yes! Go to Actions tab → Select "Cross-Platform Build" workflow → "Run workflow"

**Q: What if I need to skip a build?**
A: Include `[skip ci]` in your commit message: `git commit -m "Minor doc fix [skip ci]"`

