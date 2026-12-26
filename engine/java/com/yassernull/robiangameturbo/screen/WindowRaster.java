package com.yassernull.robiangameturbo.screen;

import java.lang.reflect.Field;

/** Scale only HWUI's drawing node. View layout and input coordinates stay intact. */
public final class WindowRaster {
    private static Object field(Object owner, String name) throws ReflectiveOperationException {
        for (Class<?> type = owner.getClass(); type != null; type = type.getSuperclass()) {
            try {
                Field field = type.getDeclaredField(name);
                field.setAccessible(true);
                return field.get(owner);
            } catch (NoSuchFieldException ignored) {
            }
        }
        throw new NoSuchFieldException(name);
    }

    public static void applyRenderer(Object renderer, int width, int height)
            throws ReflectiveOperationException {
        int sourceWidth = (Integer) field(renderer, "mSurfaceWidth");
        int sourceHeight = (Integer) field(renderer, "mSurfaceHeight");
        boolean landscape = sourceWidth > sourceHeight;
        int targetWidth = landscape ? Math.max(width, height) : Math.min(width, height);
        int targetHeight = landscape ? Math.min(width, height) : Math.max(width, height);
        scaleRoot(renderer, sourceWidth, sourceHeight, targetWidth, targetHeight);
    }

    public static void scaleRoot(
            Object renderer, int sourceWidth, int sourceHeight, int width, int height)
            throws ReflectiveOperationException {
        if (sourceWidth <= 0 || sourceHeight <= 0 || width <= 0 || height <= 0) return;
        Object node = field(renderer, "mRootNode");
        Class<?> type = node.getClass();
        type.getMethod("setPivotX", float.class).invoke(node, 0f);
        type.getMethod("setPivotY", float.class).invoke(node, 0f);
        type.getMethod("setScaleX", float.class).invoke(node, (float) width / sourceWidth);
        type.getMethod("setScaleY", float.class).invoke(node, (float) height / sourceHeight);
    }

    private static Object viewRenderer(Object view) throws ReflectiveOperationException {
        Object root = view.getClass().getMethod("getViewRootImpl").invoke(view);
        return root == null ? null : field(field(root, "mAttachInfo"), "mThreadedRenderer");
    }

    public static boolean applyView(Object view, int width, int height)
            throws ReflectiveOperationException {
        Object renderer = viewRenderer(view);
        if (renderer == null) return false;
        applyRenderer(renderer, width, height);
        return true;
    }

    /** Back to the window's own scale, for a window whose buffer is not reduced. */
    public static void clearView(Object view) throws ReflectiveOperationException {
        Object renderer = viewRenderer(view);
        if (renderer != null) scaleRoot(renderer, 1, 1, 1, 1);
    }
}
