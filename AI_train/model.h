#pragma once
#include <cstdarg>
namespace Eloquent {
    namespace ML {
        namespace Port {
            class DecisionTree {
                public:
                    /**
                    * Predict class for features vector
                    */
                    int predict(float *x) {
                        if (x[0] <= 39.64999961853027) {
                            if (x[0] <= 36.25) {
                                if (x[0] <= 35.14999961853027) {
                                    if (x[0] <= 34.95000076293945) {
                                        if (x[0] <= 34.64999961853027) {
                                            return 0;
                                        }

                                        else {
                                            return 0;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 34.875) {
                                            return 0;
                                        }

                                        else {
                                            return 0;
                                        }
                                    }
                                }

                                else {
                                    if (x[6] <= 33.040000915527344) {
                                        if (x[1] <= 54.80000114440918) {
                                            return 1;
                                        }

                                        else {
                                            return 0;
                                        }
                                    }

                                    else {
                                        if (x[2] <= 27.65000057220459) {
                                            return 0;
                                        }

                                        else {
                                            return 1;
                                        }
                                    }
                                }
                            }

                            else {
                                if (x[6] <= 16.960000038146973) {
                                    if (x[0] <= 39.14999961853027) {
                                        if (x[3] <= -1.899999976158142) {
                                            return 0;
                                        }

                                        else {
                                            return 0;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 14.664999961853027) {
                                            return 0;
                                        }

                                        else {
                                            return 1;
                                        }
                                    }
                                }

                                else {
                                    if (x[2] <= 29.84999942779541) {
                                        if (x[6] <= 24.789999961853027) {
                                            return 0;
                                        }

                                        else {
                                            return 1;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 41.125) {
                                            return 1;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }
                                }
                            }
                        }

                        else {
                            if (x[6] <= 19.460000038146973) {
                                if (x[1] <= 60.45000076293945) {
                                    if (x[6] <= 15.960000038146973) {
                                        if (x[6] <= 14.960000038146973) {
                                            return 0;
                                        }

                                        else {
                                            return 0;
                                        }
                                    }

                                    else {
                                        if (x[0] <= 42.650001525878906) {
                                            return 0;
                                        }

                                        else {
                                            return 1;
                                        }
                                    }
                                }

                                else {
                                    if (x[0] <= 47.04999923706055) {
                                        if (x[6] <= 7.789999961853027) {
                                            return 0;
                                        }

                                        else {
                                            return 1;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 12.625) {
                                            return 1;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }
                                }
                            }

                            else {
                                if (x[2] <= 34.14999961853027) {
                                    if (x[6] <= 38.875) {
                                        if (x[0] <= 42.64999961853027) {
                                            return 1;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 41.375) {
                                            return 2;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }
                                }

                                else {
                                    if (x[3] <= 0.949999988079071) {
                                        if (x[6] <= 27.375) {
                                            return 2;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }

                                    else {
                                        if (x[6] <= 24.625) {
                                            return 1;
                                        }

                                        else {
                                            return 2;
                                        }
                                    }
                                }
                            }
                        }
                    }

                protected:
                };
            }
        }
    }