package com.aino.player.playback;

import android.app.*;
import android.content.*;
import android.media.*;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.*;
import com.aino.player.MainActivity;
import static com.aino.player.MainActivity.command;

// No second player or queue. Media events go back to the aino event loop.
public final class PlaybackService extends Service {
    public static volatile boolean active;
    private MediaSession session;
    private AudioManager audio;
    private AudioFocusRequest focus;
    private PendingIntent open;
    private boolean playing;
    private static final String CHANNEL = "playback";
    private final BroadcastReceiver noisy = new BroadcastReceiver() {
        @Override public void onReceive(Context context, Intent intent) {
            if (AudioManager.ACTION_AUDIO_BECOMING_NOISY.equals(intent.getAction())) command("pause", 0);
        }
    };

    @Override public void onCreate() {
        super.onCreate();
        audio = getSystemService(AudioManager.class);
        focus = new AudioFocusRequest.Builder(AudioManager.AUDIOFOCUS_GAIN)
            .setAudioAttributes(new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_MUSIC).build())
            .setOnAudioFocusChangeListener(change -> { if (change < 0) command("pause", 0); }).build();
        getSystemService(NotificationManager.class).createNotificationChannel(
            new NotificationChannel(CHANNEL, "音乐播放", NotificationManager.IMPORTANCE_LOW));
        open = PendingIntent.getActivity(this, 0, new Intent(this, MainActivity.class), PendingIntent.FLAG_IMMUTABLE);
        session = new MediaSession(this, "Aino Player");
        session.setCallback(new MediaSession.Callback() {
            @Override public void onPlay() { command("play", 0); }
            @Override public void onPause() { command("pause", 0); }
            @Override public void onStop() { command("stop", 0); }
            @Override public void onSkipToNext() { command("next", 0); }
            @Override public void onSkipToPrevious() { command("previous", 0); }
            @Override public void onSeekTo(long pos) { command("seek", pos); }
        });
        session.setSessionActivity(open);
        session.setActive(true);
        IntentFilter filter = new IntentFilter(AudioManager.ACTION_AUDIO_BECOMING_NOISY);
        if (Build.VERSION.SDK_INT >= 33) registerReceiver(noisy, filter, RECEIVER_NOT_EXPORTED);
        else registerReceiver(noisy, filter);
        active = true;
    }

    private Notification.Action button(String name, String label, int icon) {
        Intent intent = new Intent(this, PlaybackService.class).setAction(name);
        return new Notification.Action.Builder(icon, label,
            PendingIntent.getService(this, 0, intent, PendingIntent.FLAG_IMMUTABLE)).build();
    }

    @Override public int onStartCommand(Intent intent, int flags, int startId) {
        if (intent == null) return START_NOT_STICKY;
        if (intent.getAction() != null) {
            command(intent.getAction(), 0);
            return START_NOT_STICKY;
        }
        boolean wasPlaying = playing;
        playing = intent.getIntExtra("state", 0) == 1;
        String title = intent.getStringExtra("title"), artist = intent.getStringExtra("artist");
        long duration = intent.getLongExtra("duration", 0);
        session.setMetadata(new MediaMetadata.Builder()
            .putString(MediaMetadata.METADATA_KEY_TITLE, title)
            .putString(MediaMetadata.METADATA_KEY_ARTIST, artist)
            .putLong(MediaMetadata.METADATA_KEY_DURATION, duration).build());
        session.setPlaybackState(new PlaybackState.Builder()
            .setActions(PlaybackState.ACTION_PLAY | PlaybackState.ACTION_PAUSE | PlaybackState.ACTION_PLAY_PAUSE |
                PlaybackState.ACTION_SKIP_TO_NEXT | PlaybackState.ACTION_SKIP_TO_PREVIOUS |
                PlaybackState.ACTION_STOP | (duration > 0 ? PlaybackState.ACTION_SEEK_TO : 0))
            .setState(playing ? PlaybackState.STATE_PLAYING : PlaybackState.STATE_PAUSED,
                intent.getLongExtra("position", 0), playing ? 1f : 0f).build());
        Notification notification = new Notification.Builder(this, CHANNEL)
            .setContentTitle(title).setContentText(artist).setContentIntent(open)
            .setSmallIcon(getApplicationInfo().icon).setOngoing(playing).setOnlyAlertOnce(true)
            .setStyle(new Notification.MediaStyle().setMediaSession(session.getSessionToken()).setShowActionsInCompactView(0,1,2))
            .addAction(button("previous", "上一首", android.R.drawable.ic_media_previous))
            .addAction(playing ? button("pause", "暂停", android.R.drawable.ic_media_pause)
                               : button("play", "播放", android.R.drawable.ic_media_play))
            .addAction(button("next", "下一首", android.R.drawable.ic_media_next)).build();
        startForeground(1, notification);
        if (playing && !wasPlaying && audio.requestAudioFocus(focus) != AudioManager.AUDIOFOCUS_REQUEST_GRANTED)
            command("pause", 0);
        if (!playing) {
            audio.abandonAudioFocusRequest(focus);
            stopForeground(STOP_FOREGROUND_DETACH);
        }
        return START_NOT_STICKY;
    }

    @Override public void onDestroy() {
        active = false;
        audio.abandonAudioFocusRequest(focus);
        session.release();
        unregisterReceiver(noisy);
        getSystemService(NotificationManager.class).cancel(1);
        super.onDestroy();
    }
    @Override public IBinder onBind(Intent intent) { return null; }
}
