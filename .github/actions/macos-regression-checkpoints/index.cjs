const { execFile, spawn } = require('node:child_process');
const { existsSync } = require('node:fs');
const { copyFile, mkdtemp, rm } = require('node:fs/promises');
const path = require('node:path');
const { pathToFileURL } = require('node:url');

const sdkPath = path.join(process.env.RUNNER_TEMP, 'vpp-regression-checkpoints',
  'node_modules', '@actions', 'artifact', 'lib', 'artifact.js');
const logDirectory = path.resolve('regression-logs');

async function upload(name) {
  const { DefaultArtifactClient } = await import(pathToFileURL(sdkPath));
  const snapshot = await mkdtemp(path.join(process.env.RUNNER_TEMP, 'vpp-checkpoint-'));
  try {
    const files = [];
    for (const filename of ['full-console.log', 'runner-resources.log']) {
      const destination = path.join(snapshot, filename);
      await copyFile(path.join(logDirectory, filename), destination);
      files.push(destination);
    }
    const { id, size } = await new DefaultArtifactClient().uploadArtifact(name, files, snapshot, {
      retentionDays: Math.min(7, Number(process.env.GITHUB_RETENTION_DAYS) || 7),
    });
    console.log(`Uploaded ${name} (artifact ${id}, ${size} bytes)`);
  } finally {
    await rm(snapshot, { recursive: true, force: true });
  }
}

function runRegression() {
  const childEnv = { ...process.env };
  delete childEnv.ACTIONS_RUNTIME_TOKEN;
  delete childEnv.ACTIONS_ID_TOKEN_REQUEST_TOKEN;
  const regression = spawn('bash', ['-eo', 'pipefail', '-c', process.env.INPUT_COMMAND], {
    env: childEnv,
    stdio: 'inherit',
  });

  let timer;
  let uploading = false;
  let minutes = 0;
  if (existsSync(sdkPath)) {
    timer = setInterval(() => {
      minutes += 1;
      if (uploading || (minutes !== 1 && minutes % 5 !== 0)) return;
      const attempt = process.env.GITHUB_RUN_ATTEMPT || '1';
      const name = `macos-regression-checkpoint-${attempt}-${String(minutes).padStart(3, '0')}`;
      uploading = true;
      // Bound each upload independently so a slow network cannot stall the regression.
      execFile(process.execPath, [__filename, '--upload', name], {
        timeout: 60000,
        killSignal: 'SIGKILL',
      }, (error, stdout, stderr) => {
        uploading = false;
        if (stdout) process.stdout.write(stdout);
        if (stderr) process.stderr.write(stderr);
        if (error) console.log(`::warning::Failed to upload ${name}`);
      });
    }, 60000);
  } else {
    console.log('::warning::Artifact SDK unavailable. Live regression checkpoints are disabled.');
  }

  regression.on('error', error => {
    clearInterval(timer);
    console.error(`Could not start macOS regression: ${error.message}`);
    process.exitCode = 1;
  });
  regression.on('close', (code, signal) => {
    clearInterval(timer);
    if (signal) console.error(`macOS regression exited on signal ${signal}`);
    process.exitCode = code ?? 1;
  });
}

if (process.argv[2] === '--upload') {
  upload(process.argv[3]).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
  });
} else {
  runRegression();
}
