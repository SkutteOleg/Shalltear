using Shalltear;

// on the ball (wall hit -> buzz + bump sound)
public sealed class TiltBall : Behavior, IPhysicsListener {
	internal TiltTable? table;

	public void OnCollisionEnter(in Collision collision) {
		SceneObject? other = collision.Object;
		if (table == null || other == null || other.Name == "Floor") {
			return;
		}
		table.CountBump();
		// short, soft buzz (long = error)
		Haptics.Vibrate(0.03f, 0.6f);
		AudioSource? audio = Owner.GetComponent<AudioSource>();
		if (audio != null && table.bumpSound != null) {
			audio.PlayOneShot(table.bumpSound, 1f);
		}
	}
}
